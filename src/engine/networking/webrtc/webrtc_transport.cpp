#include "webrtc_transport.hpp"

#include <algorithm>
#include <cassert>
#include <deque>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "inbox.hpp"
#include "peer.hpp"

namespace engine::networking {

namespace {

using Clock = std::chrono::steady_clock;

// The library's limit on a Message it receives: above ours, so a longer one it cuts short is still too long.
constexpr std::size_t kLibraryReceiveLimit = kWebRtcLargestReliable + 1;

constexpr webrtc::InboxLimits kServerInbox{
	.largestReliable = kWebRtcLargestReliable,
	.largestUnreliable = kWebRtcLargestUnreliable,
	.reliableBytes = kWebRtcServerReceiveQueueBytes,
	.reliableMessages = 2048,
	.unreliableBytes = std::size_t{256} * 1024,
	.unreliableMessages = 1024,
};
// A Client trusts its Server with a whole world at once.
constexpr webrtc::InboxLimits kClientInbox{
	.largestReliable = kWebRtcLargestReliable,
	.largestUnreliable = kWebRtcLargestUnreliable,
	.reliableBytes = std::size_t{64} * 1024 * 1024,
	.reliableMessages = std::size_t{64} * 1024,
	.unreliableBytes = std::size_t{4} * 1024 * 1024,
	.unreliableMessages = 4096,
};

// How long the destructor waits for peers to have the reliable Messages sent to them.
constexpr std::chrono::milliseconds kDestructorLinger{500};
// How long the end that was told goodbye waits for the other to close, and any end for its own close to finish.
constexpr std::chrono::milliseconds kCloseWait{1000};

// How often a peer is asked whether it is there: often enough for a few answers within the silence setting.
constexpr std::chrono::milliseconds kShortestPingInterval{150};
constexpr std::chrono::milliseconds kLongestPingInterval{1000};

// The pings remembered for their answers: more than are sent within any silence a connection is given.
constexpr std::size_t kMostPings = 128;

constexpr const char* kOverflowReason = "too much was waiting to be sent";

// Cut to what a goodbye carries, between two UTF-8 characters.
std::string CutReason(const std::string_view reason) {
	std::size_t size = std::min(reason.size(), webrtc::kLargestReason);
	while (size < reason.size() && size > 0 && (static_cast<unsigned char>(reason[size]) & 0xC0) == 0x80) {
		--size;
	}
	return std::string(reason.substr(0, size));
}

// What a player is told of PROTOCOL.md's error codes.
DisconnectKind KindOf(const std::string_view code) {
	if (code == "code_not_found" || code == "wrong_game") {
		return DisconnectKind::CodeNotFound;
	}
	if (code == "outdated_version") {
		return DisconnectKind::OutdatedGame;
	}
	if (code == "server_not_responding") {
		return DisconnectKind::Other;
	}
	return DisconnectKind::ServiceUnreachable;
}

} // namespace

struct WebRtcTransport::Impl {
	struct Connection {
		SignalPeer signalPeer{0};
		// Both empty on a connecting end until signaling is ready for its offer.
		std::shared_ptr<webrtc::Inbox> inbox{};
		std::unique_ptr<webrtc::IPeer> peer{};
		Clock::time_point started{};
		// Whether Connected or Accepted has gone out for it.
		bool open{false};
		bool answered{false};
		std::size_t largestReliable{0};
		std::size_t largestUnreliable{0};
		std::optional<std::string> address{};
		// Silence: the oldest ping nothing has arrived since, and the send queue at the last look.
		Clock::time_point lastPing{};
		std::optional<Clock::time_point> unanswered{};
		std::size_t buffered{0};
		// The reliable bytes sent, and of them those an answered ping has followed. Each ping carries a number the peer
		// can't guess, and follows them on the reliable channel, so its echo says they arrived.
		std::uint64_t sent{0};
		std::uint64_t acknowledged{0};
		struct Ping {
			std::string token;
			std::uint64_t sent;
		};
		std::deque<Ping> pings{};
		// Why this end gave it up, for the next Poll() to report.
		std::optional<webrtc::Ended> failed{};
		// A reliable Message the channel wouldn't take.
		bool sendFailed{false};
	};

	// A connection that is over here, kept until the other side has what was sent.
	struct Closing {
		std::shared_ptr<webrtc::Inbox> inbox;
		std::unique_ptr<webrtc::IPeer> peer;
		// Whether the other side's goodbye, or its close, is still to come before this end closes.
		bool waiting;
		Clock::time_point deadline;
	};

	std::shared_ptr<ISignaling> signaling;
	WebRtcSettings settings;
	bool listening{false};
	bool connected{false};
	std::vector<IceServer> iceServers;
	// A connecting end has been told them, if only an empty list.
	bool signalingReady{false};
	std::map<ConnectionId, Connection> connections;
	// Those the last Poll() reported gone, which still answer until the next.
	std::map<ConnectionId, Connection> ended;
	std::vector<Closing> closing;
	std::random_device random;

	[[nodiscard]] const Connection* Find(const ConnectionId id) const {
		if (const auto found = connections.find(id); found != connections.end()) {
			return found->second.open ? &found->second : nullptr;
		}
		const auto found = ended.find(id);
		return found == ended.end() ? nullptr : &found->second;
	}

	// An open connection that still carries Messages.
	[[nodiscard]] Connection* Open(const ConnectionId id) {
		const auto found = connections.find(id);
		return found != connections.end() && found->second.open && !found->second.failed ? &found->second : nullptr;
	}

	// The connection still being set up that signaling knows by this number. An open one needs no more signaling, and its
	// number may by now be another Client's.
	[[nodiscard]] std::map<ConnectionId, Connection>::iterator FindSignaled(const SignalPeer signalPeer) {
		return std::ranges::find_if(connections, [signalPeer](const auto& entry) {
			return entry.second.signalPeer == signalPeer && !entry.second.open && !entry.second.failed;
		});
	}

	// Says this end needs no more signaling for a connection that is ending. An open one said so as it opened.
	void Finish(const Connection& connection) const {
		if (!connection.open) {
			signaling->Finished(connection.signalPeer);
		}
	}

	// False when the platform can't make one.
	bool Start(Connection& connection) {
		connection.inbox = std::make_shared<webrtc::Inbox>(listening ? kServerInbox : kClientInbox);
		connection.peer = webrtc::MakePeer(
			{
				.iceServers = iceServers,
				.bindAddress = settings.bindAddress,
				.receiveLimit = kLibraryReceiveLimit,
				.offers = !listening,
			},
			connection.inbox
		);
		if (!connection.peer) {
			connection.failed = webrtc::Ended{"couldn't start a WebRTC connection"};
		}
		return connection.peer != nullptr;
	}

	void HandleSignal(const SignalEvent& event) {
		if (const auto* servers = std::get_if<SignalIceServers>(&event.what)) {
			iceServers = servers->servers;
			signalingReady = true;
			return;
		}
		auto found = FindSignaled(event.peer);
		if (const auto* description = std::get_if<SignalDescription>(&event.what)) {
			if (listening && description->kind == "offer") {
				// A second offer under a number is another Client's, and whoever made the first has gone.
				if (found != connections.end()) {
					Retire(found->second, false, kCloseWait);
					connections.erase(found);
				}
				const ConnectionId id = NextConnectionId();
				Connection& connection = connections[id];
				connection.signalPeer = event.peer;
				connection.started = Clock::now();
				connection.answered = true;
				if (!Start(connection) || !connection.peer->SetRemoteDescription(*description)) {
					signaling->Finished(event.peer);
					connections.erase(id);
				}
			}
			else if (!listening && found != connections.end() && description->kind == "answer") {
				Connection& connection = found->second;
				if (connection.peer && !connection.answered) {
					connection.answered = true;
					if (!connection.peer->SetRemoteDescription(*description)) {
						connection.failed = webrtc::Ended{"the Server's answer can't be used"};
					}
				}
			}
		}
		else if (const auto* candidate = std::get_if<SignalCandidate>(&event.what)) {
			if (found != connections.end() && found->second.peer && found->second.answered) {
				found->second.peer->AddRemoteCandidate(*candidate);
			}
		}
		else if (const auto* error = std::get_if<SignalError>(&event.what)) {
			if (!listening && found != connections.end() && !found->second.open) {
				found->second.failed = webrtc::Ended{
					.reason = error->message.empty() ? error->code : error->message,
					.kind = KindOf(error->code),
					.code = error->code,
				};
			}
		}
	}

	// Lets a connection go, waiting for the other side first when `waiting`.
	void Retire(Connection& connection, const bool waiting, const std::chrono::milliseconds wait) {
		if (connection.peer) {
			if (!waiting) {
				connection.peer->Close();
			}
			closing.push_back({
				.inbox = connection.inbox,
				.peer = std::move(connection.peer),
				.waiting = waiting,
				.deadline = Clock::now() + wait,
			});
		}
	}

	// Says goodbye, if the channels are there to carry it, and lets the connection go.
	void SayGoodbye(Connection& connection, const std::string_view reason) {
		const bool said = connection.peer
						  && connection.inbox->Open()
						  && connection.peer->SendText(webrtc::kGoodbye + CutReason(reason));
		Retire(connection, said, said ? settings.silence : kCloseWait);
	}

	void CloseDelivered() {
		const auto now = Clock::now();
		std::erase_if(closing, [now](Closing& close) {
			static_cast<void>(close.inbox->Take(true)); // nothing more of it reaches this end
			if (close.waiting && (close.inbox->Acknowledged() || close.inbox->Closed())) {
				close.waiting = false;
				close.peer->Close();
				close.deadline = std::min(close.deadline, now + kCloseWait);
			}
			return now >= close.deadline || (!close.waiting && close.peer->Closed());
		});
	}

	// One connection's part of a Poll(). `failed` is set on one that is over.
	void PollConnection(const ConnectionId id, Connection& connection, std::vector<TransportEvent>& events) {
		// A listening end says nothing of a connection it never reported.
		const auto end = [&](const webrtc::Ended& why) {
			if (connection.open || !listening) {
				events.emplace_back(
					Disconnected{
						.connection = id,
						.reason = why.reason,
						.kind = connection.open ? DisconnectKind::Other : why.kind,
						.code = why.code,
					}
				);
			}
			Finish(connection);
			connection.failed = why;
		};
		const auto now = Clock::now();
		if (connection.failed) {
			end(*connection.failed);
			return;
		}
		if (!connection.peer) {
			if (signalingReady) {
				Start(connection);
			}
			if (connection.failed || now - connection.started >= settings.setupTimeout) {
				end(connection.failed.value_or(
					webrtc::Ended{"signaling didn't answer in time", DisconnectKind::ServiceUnreachable}
				));
			}
			return;
		}
		if (const auto broken = connection.inbox->Broken()) {
			SayGoodbye(connection, *broken);
			end({*broken});
			return;
		}

		if (!connection.open && connection.inbox->Open()) {
			const std::size_t remote = connection.peer->RemoteReceiveLimit();
			// The module's own Messages have to fit in one packet of the peer's.
			if (remote < kWebRtcLargestUnreliable) {
				constexpr const char* kTooSmall = "it takes only Messages that are too small";
				SayGoodbye(connection, kTooSmall);
				end({kTooSmall});
				return;
			}
			connection.open = true;
			connection.largestReliable = std::min(kWebRtcLargestReliable, remote);
			connection.largestUnreliable = std::min(kWebRtcLargestUnreliable, remote);
			connection.address = connection.peer->RemoteAddress();
			signaling->Finished(connection.signalPeer);
			if (listening) {
				events.emplace_back(Accepted{id});
			}
			else {
				events.emplace_back(Connected{id});
			}
		}
		auto taken = connection.inbox->Take(connection.open);
		if (!connection.open) {
			for (const auto& signal : taken.signals) {
				std::visit([&](const auto& message) { signaling->Send(connection.signalPeer, message); }, signal);
			}
			// Ended before it was open, what it had sent waits in vain.
			if (const auto closed = connection.inbox->Closed()) {
				end(*closed);
				Retire(connection, false, kCloseWait);
			}
			else if (now - connection.started >= settings.setupTimeout) {
				end(connection.answered ? webrtc::Ended{"no route to the peer was found", DisconnectKind::NoRoute}
										: webrtc::Ended{"the peer didn't answer in time"});
				Retire(connection, false, kCloseWait);
			}
			return;
		}

		for (auto& payload : taken.unreliable) {
			events.emplace_back(Received{.connection = id, .lane = Lane::Unreliable, .payload = std::move(payload)});
		}
		for (auto& arrival : taken.reliable) {
			if (auto* payload = std::get_if<webrtc::Inbox::Payload>(&arrival)) {
				events.emplace_back(Received{.connection = id, .lane = Lane::Reliable, .payload = std::move(*payload)});
			}
			else if (const auto* goodbye = std::get_if<webrtc::Goodbye>(&arrival)) {
				end({goodbye->reason});
				// The acknowledgement is on its way, so the other side closes.
				Retire(connection, true, kCloseWait);
				return;
			}
			else {
				end(std::get<webrtc::Ended>(arrival));
				Retire(connection, false, kCloseWait);
				return;
			}
		}
		if (connection.sendFailed) {
			SayGoodbye(connection, "a Message couldn't be sent");
			end({"a Message couldn't be sent"});
			return;
		}
		Listen(connection, now);
		if (Silent(connection, now) >= settings.silence) {
			end({"nothing arrived from the peer for too long"});
			Retire(connection, false, kCloseWait);
		}
	}

	// Asks the peer whether it is there. Its library's thread answers, whatever its game loop is doing.
	void Listen(Connection& connection, const Clock::time_point now) {
		for (const std::string& echo : connection.inbox->TakeEchoes()) {
			const auto answered = std::ranges::find(connection.pings, echo, &Connection::Ping::token);
			if (answered != connection.pings.end()) {
				connection.acknowledged = answered->sent;
				connection.pings.erase(connection.pings.begin(), std::next(answered));
			}
		}
		// A send queue that drained says the peer's machine took it, even with an answer still behind it.
		const std::size_t buffered = connection.peer->Buffered();
		const bool drained = buffered < connection.buffered;
		connection.buffered = buffered;
		if (drained || (connection.unanswered && connection.inbox->Heard() >= *connection.unanswered)) {
			connection.unanswered.reset();
		}
		// More often while bytes wait to be known to have arrived.
		const auto interval =
			connection.sent > connection.acknowledged
				? Clock::duration{kShortestPingInterval}
				: std::clamp<Clock::duration>(settings.silence / 4, kShortestPingInterval, kLongestPingInterval);
		if (now - connection.lastPing < interval) {
			return;
		}
		const std::string token = std::to_string((std::uint64_t{random()} << 32) | random());
		if (connection.peer->SendText(webrtc::kPing + token)) {
			connection.pings.push_back({token, connection.sent});
			if (connection.pings.size() > kMostPings) {
				connection.pings.pop_front();
			}
			connection.lastPing = now;
			if (!connection.unanswered) {
				connection.unanswered = now;
			}
		}
	}

	// Time without a question outstanding isn't counted, so this end's own blocked loop costs the peer nothing.
	[[nodiscard]] static Clock::duration Silent(const Connection& connection, const Clock::time_point now) {
		if (!connection.unanswered) {
			return {};
		}
		return std::max(now - std::max(*connection.unanswered, connection.inbox->Heard()), Clock::duration{});
	}
};

WebRtcTransport::WebRtcTransport(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

std::unique_ptr<WebRtcTransport>
WebRtcTransport::MakeConnectingEnd(std::shared_ptr<ISignaling> signaling, const WebRtcSettings& settings) {
	auto impl = std::make_unique<Impl>();
	impl->signaling = std::move(signaling);
	impl->settings = settings;
	return std::unique_ptr<WebRtcTransport>(new WebRtcTransport(std::move(impl)));
}

std::unique_ptr<WebRtcTransport>
WebRtcTransport::MakeListeningEnd(std::shared_ptr<ISignaling> signaling, const WebRtcSettings& settings) {
	auto end = MakeConnectingEnd(std::move(signaling), settings);
	end->impl->listening = true;
	return end;
}

WebRtcTransport::~WebRtcTransport() {
	for (auto& [id, connection] : impl->connections) {
		impl->SayGoodbye(connection, "transport closed");
		impl->Finish(connection);
	}
	impl->connections.clear();
	std::vector<webrtc::Lingering> lingering;
	for (Impl::Closing& close : impl->closing) {
		if (close.waiting) {
			lingering.push_back({
				.peer = std::move(close.peer),
				.delivered = [inbox = close.inbox] { return inbox->Acknowledged() || inbox->Closed().has_value(); },
			});
		}
	}
	webrtc::CloseWhenDelivered(std::move(lingering), kDestructorLinger);
}

std::expected<ConnectionId, std::string> WebRtcTransport::Connect(std::string_view /*address*/) {
	if (impl->listening) {
		return std::unexpected("a listening end only accepts");
	}
	if (impl->connected) {
		return std::unexpected("a WebRTC end connects once");
	}
	impl->connected = true;
	const ConnectionId id = NextConnectionId();
	impl->connections[id].started = Clock::now();
	return id;
}

void WebRtcTransport::Send(const ConnectionId connection, const Lane lane, const std::span<const std::byte> payload) {
	Impl::Connection* open = impl->Open(connection);
	if (open == nullptr) {
		return;
	}
	assert(payload.size() <= (lane == Lane::Reliable ? open->largestReliable : open->largestUnreliable));
	if (open->peer->Buffered() + payload.size() > impl->settings.sendQueueBytes) {
		if (lane == Lane::Reliable) {
			// The Lane has lost a Message, so the connection can't go on. Dropped at once: a goodbye would wait behind
			// everything queued.
			open->failed = webrtc::Ended{kOverflowReason};
			open->peer.reset();
		}
		return;
	}
	if (!open->peer->Send(lane, payload) && lane == Lane::Reliable) {
		open->sendFailed = true;
	}
	else if (lane == Lane::Reliable) {
		open->sent += payload.size();
	}
	open->buffered = open->peer->Buffered();
}

void WebRtcTransport::Disconnect(const ConnectionId connection, const std::string_view reason) {
	const auto found = impl->connections.find(connection);
	if (found == impl->connections.end()) {
		return;
	}
	impl->SayGoodbye(found->second, reason);
	impl->Finish(found->second);
	impl->connections.erase(found);
	impl->CloseDelivered();
}

std::size_t WebRtcTransport::LargestMessage(const ConnectionId connection, const Lane lane) const {
	const Impl::Connection* found = impl->Find(connection);
	if (found == nullptr) {
		return 0;
	}
	return lane == Lane::Reliable ? found->largestReliable : found->largestUnreliable;
}

std::size_t WebRtcTransport::Unacknowledged(const ConnectionId connection) const {
	const Impl::Connection* open = impl->Open(connection);
	return open == nullptr ? 0 : static_cast<std::size_t>(open->sent - open->acknowledged);
}

std::optional<std::string> WebRtcTransport::RemoteAddress(const ConnectionId connection) const {
	const Impl::Connection* found = impl->Find(connection);
	return found == nullptr ? std::nullopt : found->address;
}

std::optional<std::chrono::microseconds> WebRtcTransport::SilentFor(const ConnectionId connection) const {
	const Impl::Connection* open = impl->Open(connection);
	if (open == nullptr) {
		return std::nullopt;
	}
	return std::chrono::duration_cast<std::chrono::microseconds>(Impl::Silent(*open, Clock::now()));
}

std::vector<TransportEvent> WebRtcTransport::Poll() {
	impl->ended.clear();
	for (const SignalEvent& event : impl->signaling->Poll()) {
		impl->HandleSignal(event);
	}
	std::vector<TransportEvent> events;
	for (auto it = impl->connections.begin(); it != impl->connections.end();) {
		impl->PollConnection(it->first, it->second, events);
		if (it->second.failed) {
			impl->ended.insert(impl->connections.extract(it++));
		}
		else {
			++it;
		}
	}
	impl->CloseDelivered();
	return events;
}

} // namespace engine::networking
