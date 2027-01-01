#include "gns_transport.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "address.hpp"
#include "engine/networking/session.hpp"
#include "library.hpp"

namespace engine::networking {

namespace {

// GameNetworkingSockets' lanes, one for each of the seam's, so a backed-up reliable one doesn't hold up the other.
constexpr std::uint16_t kReliableLane = 0;
constexpr std::uint16_t kUnreliableLane = 1;
constexpr int kLaneCount = 2;

constexpr std::size_t kLargestReliable = k_cbMaxSteamNetworkingSocketsMessageSizeSend;
// What goes in one packet, so an unreliable Message is never split and lost by halves.
constexpr std::size_t kLargestUnreliable = 1200;

// GameNetworkingSockets has no congestion control and sends at 256 KB/s unless told otherwise, which would cap a fast
// link. This is out of the way: networking's own pacing decides how fast reliable data goes (ADR 0019).
constexpr int kSendRate = 32 * 1024 * 1024;

// How many Messages may wait, received and not yet polled, beside the bytes.
constexpr int kServerReceiveQueueMessages = 2048;
constexpr int kClientReceiveQueueBytes = 64 * 1024 * 1024;
constexpr int kClientReceiveQueueMessages = 64 * 1024;

// The most Messages one Poll() takes from one connection, so a peer that sends as fast as they are read can't keep the
// Poll from returning.
constexpr int kMostPerPoll = 4096;
constexpr int kReceiveBatch = 64;

// How long the destructor waits for peers to have the reliable Messages sent to them.
constexpr std::chrono::milliseconds kDestructorLinger{500};

// The library keeps this much of a close's reason.
constexpr std::size_t kLargestReason = k_cchSteamNetworkingMaxConnectionCloseReason - 1;

constexpr const char* kOverflowReason = "too much was waiting to be sent";

// Cut to what the library keeps, between two UTF-8 characters.
std::string CutReason(const std::string_view reason) {
	std::size_t size = std::min(reason.size(), kLargestReason);
	while (size < reason.size() && size > 0 && (static_cast<unsigned char>(reason[size]) & 0xC0) == 0x80) {
		--size;
	}
	return std::string(reason.substr(0, size));
}

std::vector<SteamNetworkingConfigValue_t> Options(const GnsSettings& settings, const bool listening) {
	std::vector<SteamNetworkingConfigValue_t> options;
	const auto set = [&options](const ESteamNetworkingConfigValue name, const std::size_t value) {
		options.emplace_back().SetInt32(name, static_cast<int32>(value));
	};
	// There are no certificates, so a connection is encrypted but not authenticated.
	set(k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 2);
	set(k_ESteamNetworkingConfig_TimeoutConnected, static_cast<std::size_t>(settings.silence.count()));
	set(k_ESteamNetworkingConfig_SendBufferSize, settings.sendQueueBytes);
	set(k_ESteamNetworkingConfig_SendRateMin, kSendRate);
	set(k_ESteamNetworkingConfig_SendRateMax, kSendRate);
	set(k_ESteamNetworkingConfig_RecvBufferSize, listening ? kGnsServerReceiveQueueBytes : kClientReceiveQueueBytes);
	set(k_ESteamNetworkingConfig_RecvBufferMessages,
		listening ? kServerReceiveQueueMessages : kClientReceiveQueueMessages);
	return options;
}

SteamNetworkingIPAddr ToLibrary(const gns::IpBytes& ip, const std::uint16_t port) {
	SteamNetworkingIPAddr address{};
	address.Clear();
	if (ip.v6) {
		address.SetIPv6(ip.bytes.data(), port);
	}
	else {
		const auto& b = ip.bytes;
		address.SetIPv4(
			(std::uint32_t{b[0]} << 24) | (std::uint32_t{b[1]} << 16) | (std::uint32_t{b[2]} << 8) | b[3],
			port
		);
	}
	return address;
}

// A numeric IP address, or `localhost`, which needs no lookup and means IPv4 here.
std::optional<SteamNetworkingIPAddr> ParseNumeric(const std::string& host, const std::uint16_t port) {
	SteamNetworkingIPAddr address{};
	if (!address.ParseString(host == "localhost" ? "127.0.0.1" : host.c_str())) {
		return std::nullopt;
	}
	address.m_port = port;
	return address;
}

bool IsClosed(const ESteamNetworkingConnectionState state) {
	return state != k_ESteamNetworkingConnectionState_Connecting
		   && state != k_ESteamNetworkingConnectionState_FindingRoute
		   && state != k_ESteamNetworkingConnectionState_Connected;
}

// The reliable bytes sent on a connection that its peer hasn't acknowledged.
int UnacknowledgedBytes(const HSteamNetConnection handle) {
	SteamNetConnectionRealTimeStatus_t status{};
	if (SteamNetworkingSockets()->GetConnectionRealTimeStatus(handle, &status, 0, nullptr) != k_EResultOK) {
		return 0;
	}
	return status.m_cbPendingReliable + status.m_cbSentUnackedReliable;
}

} // namespace

struct GnsTransport::Impl {
	struct Connection {
		// Invalid while the name is looked up.
		HSteamNetConnection handle{k_HSteamNetConnection_Invalid};
		std::optional<gns::Lookup> lookup{};
		std::string host{};
		std::uint16_t port{0};
		// Whether Connected or Accepted has gone out for it.
		bool open{false};
		std::optional<std::string> address{};
		// When the peer's machine was last heard, on the library's clock.
		SteamNetworkingMicroseconds heard{0};
		// Since when reliable data has waited for an acknowledgement. Empty when none does.
		std::optional<SteamNetworkingMicroseconds> unanswered{};
		// What was unacknowledged at the last look, plus what was sent since: less than this now means an answer came.
		int unacknowledged{0};
		// Why this end gave it up, for the next Poll() to report.
		std::optional<std::string> failed{};
	};

	// A connection this end has closed, kept until the peer has what was sent.
	struct Closing {
		HSteamNetConnection handle;
		std::string reason;
		std::chrono::steady_clock::time_point deadline;
	};

	// First, so the library is still up while everything below goes.
	std::unique_ptr<gns::Library> library;
	GnsSettings settings;
	// Set on a listening end only.
	std::unique_ptr<gns::ListenSocket> listener;
	std::map<ConnectionId, Connection> connections;
	// Those the last Poll() reported gone, which still answer until the next.
	std::map<ConnectionId, Connection> ended;
	std::vector<Closing> closing;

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

	void ConnectTo(Connection& connection, const SteamNetworkingIPAddr& remote) {
		auto options = Options(settings, false);
		connection.handle =
			SteamNetworkingSockets()->ConnectByIPAddress(remote, static_cast<int>(options.size()), options.data());
		if (connection.handle == k_HSteamNetConnection_Invalid) {
			connection.failed = std::format("couldn't start a connection to '{}'", connection.host);
			return;
		}
		SteamNetworkingSockets()->ConfigureConnectionLanes(connection.handle, kLaneCount, nullptr, nullptr);
	}

	// Takes what has arrived, and returns how many Messages that was.
	static int Receive(const ConnectionId id, Connection& connection, std::vector<TransportEvent>* events) {
		std::array<SteamNetworkingMessage_t*, kReceiveBatch> messages{};
		int taken = 0;
		int count = 0;
		while (taken < kMostPerPoll
			   && (count = SteamNetworkingSockets()
							   ->ReceiveMessagesOnConnection(connection.handle, messages.data(), kReceiveBatch))
					  > 0) {
			for (int i = 0; i < count; ++i) {
				SteamNetworkingMessage_t* message = messages[i];
				if (events != nullptr) {
					connection.heard = std::max(connection.heard, message->m_usecTimeReceived);
					const auto* data = static_cast<const std::byte*>(message->m_pData);
					events->emplace_back(
						Received{
							.connection = id,
							.lane = message->m_idxLane == kReliableLane ? Lane::Reliable : Lane::Unreliable,
							.payload = std::vector<std::byte>(data, data + message->m_cbSize),
						}
					);
				}
				message->Release();
			}
			taken += count;
		}
		return taken;
	}

	// Closes what the peer has everything of, what has closed by itself, and what has waited too long.
	void CloseDelivered() {
		const auto now = std::chrono::steady_clock::now();
		std::erase_if(closing, [now](const Closing& close) {
			SteamNetConnectionInfo_t info{};
			if (!SteamNetworkingSockets()->GetConnectionInfo(close.handle, &info) || IsClosed(info.m_eState)) {
				SteamNetworkingSockets()->CloseConnection(close.handle, 0, nullptr, false);
				return true;
			}
			if (UnacknowledgedBytes(close.handle) > 0 && now < close.deadline) {
				Connection discard{.handle = close.handle};
				Receive({}, discard, nullptr);
				return false;
			}
			SteamNetworkingSockets()
				->CloseConnection(close.handle, k_ESteamNetConnectionEnd_App_Generic, close.reason.c_str(), true);
			return true;
		});
	}

	void Close(const ConnectionId id, const std::string_view reason) {
		const auto found = connections.find(id);
		if (found == connections.end()) {
			return;
		}
		const Connection& connection = found->second;
		if (connection.handle != k_HSteamNetConnection_Invalid && !connection.failed) {
			if (connection.open) {
				closing.push_back({
					.handle = connection.handle,
					.reason = CutReason(reason),
					.deadline = std::chrono::steady_clock::now() + settings.silence,
				});
			}
			else {
				SteamNetworkingSockets()->CloseConnection(
					connection.handle,
					k_ESteamNetConnectionEnd_App_Generic,
					CutReason(reason).c_str(),
					false
				);
			}
		}
		connections.erase(found);
		CloseDelivered();
	}

	// One connection's part of a Poll().
	void PollConnection(const ConnectionId id, Connection& connection, std::vector<TransportEvent>& events) {
		if (connection.lookup) {
			if (!connection.lookup->Done()) {
				return;
			}
			const auto found = connection.lookup->Found();
			connection.lookup.reset();
			if (!found) {
				events.emplace_back(
					Disconnected{
						.connection = id,
						.reason = std::format("couldn't find the address of '{}'", connection.host),
						.kind = DisconnectKind::NoRoute,
					}
				);
				connection.failed.emplace();
				return;
			}
			ConnectTo(connection, ToLibrary(*found, connection.port));
		}
		if (connection.failed) {
			events.emplace_back(Disconnected{.connection = id, .reason = *connection.failed});
			return;
		}

		// Read before the Messages: everything that came before a close is then there to take.
		SteamNetConnectionInfo_t info{};
		const bool known = SteamNetworkingSockets()->GetConnectionInfo(connection.handle, &info);
		const bool closed = !known || IsClosed(info.m_eState);
		const auto now = SteamNetworkingUtils()->GetLocalTimestamp();

		std::vector<TransportEvent> received;
		Receive(id, connection, &received);
		if (!connection.open && (info.m_eState == k_ESteamNetworkingConnectionState_Connected || !received.empty())) {
			Opened(connection, info, now);
			events.emplace_back(Connected{id});
		}
		std::ranges::move(received, std::back_inserter(events));

		if (closed) {
			events.emplace_back(
				Disconnected{.connection = id, .reason = known ? info.m_szEndDebug : "the connection was lost"}
			);
			SteamNetworkingSockets()->CloseConnection(connection.handle, 0, nullptr, false);
			connection.failed.emplace();
		}
		else if (connection.open) {
			const int unacknowledged = UnacknowledgedBytes(connection.handle);
			if (unacknowledged < connection.unacknowledged) {
				connection.heard = now;
			}
			connection.unacknowledged = unacknowledged;
			if (unacknowledged == 0) {
				connection.unanswered.reset();
			}
			else if (!connection.unanswered) {
				connection.unanswered = now;
			}
		}
	}

	static void
	Opened(Connection& connection, const SteamNetConnectionInfo_t& info, const SteamNetworkingMicroseconds now) {
		connection.open = true;
		connection.heard = std::max(connection.heard, now);
		std::array<char, SteamNetworkingIPAddr::k_cchMaxString> text{};
		info.m_addrRemote.ToString(text.data(), text.size(), true);
		connection.address = text.data();
	}
};

GnsTransport::GnsTransport(std::unique_ptr<Impl> impl) : impl(std::move(impl)) {}

std::expected<std::unique_ptr<GnsTransport>, std::string> GnsTransport::MakeConnectingEnd(const GnsSettings& settings) {
	auto library = gns::Library::Acquire();
	if (!library) {
		return std::unexpected(library.error());
	}
	auto impl = std::make_unique<Impl>();
	impl->library = std::move(*library);
	impl->settings = settings;
	return std::unique_ptr<GnsTransport>(new GnsTransport(std::move(impl)));
}

std::expected<std::unique_ptr<GnsTransport>, std::string> GnsTransport::MakeListeningEnd(
	const std::uint16_t port,
	const std::string_view bindAddress,
	const GnsSettings& settings
) {
	if (port == 0) {
		return std::unexpected("choose a UDP port to listen on");
	}
	auto end = MakeConnectingEnd(settings);
	if (!end) {
		return end;
	}
	SteamNetworkingIPAddr address{};
	address.Clear();
	address.m_port = port;
	if (!bindAddress.empty()) {
		const auto numeric = ParseNumeric(std::string(bindAddress), port);
		if (!numeric) {
			return std::unexpected(std::format("'{}' isn't an IP address to listen on", bindAddress));
		}
		address = *numeric;
	}
	auto& listener = (*end)->impl->listener;
	listener = std::make_unique<gns::ListenSocket>(address, Options(settings, true));
	if (!listener->Listening()) {
		return std::unexpected(std::format("can't listen on UDP port {}; is something else using it?", port));
	}
	return end;
}

GnsTransport::~GnsTransport() {
	while (!impl->connections.empty()) {
		impl->Close(impl->connections.begin()->first, "transport closed");
	}
	const auto deadline = std::chrono::steady_clock::now() + kDestructorLinger;
	for (auto& close : impl->closing) {
		close.deadline = std::min(close.deadline, deadline);
	}
	while (!impl->closing.empty()) {
		std::this_thread::sleep_for(std::chrono::milliseconds{1});
		impl->CloseDelivered();
	}
}

std::expected<ConnectionId, std::string> GnsTransport::Connect(const std::string_view address) {
	if (impl->listener) {
		return std::unexpected("a listening end only accepts");
	}
	const auto split = gns::SplitAddress(address, kGnsDefaultPort);
	if (!split) {
		return std::unexpected(std::format("'{}' isn't a host and port", address));
	}
	const ConnectionId id = NextConnectionId();
	Impl::Connection& connection = impl->connections[id];
	connection.host = split->host;
	connection.port = split->port;
	if (const auto numeric = ParseNumeric(split->host, split->port)) {
		impl->ConnectTo(connection, *numeric);
	}
	else {
		connection.lookup.emplace(split->host);
	}
	return id;
}

void GnsTransport::Send(const ConnectionId connection, const Lane lane, const std::span<const std::byte> payload) {
	assert(payload.size() <= (lane == Lane::Reliable ? kLargestReliable : kLargestUnreliable));
	Impl::Connection* open = impl->Open(connection);
	if (open == nullptr) {
		return;
	}
	// No Nagle: the caller sends once per Frame or Tick and wants it on the wire now.
	SteamNetworkingMessage_t* message = SteamNetworkingUtils()->AllocateMessage(static_cast<int>(payload.size()));
	if (!payload.empty()) {
		std::memcpy(message->m_pData, payload.data(), payload.size());
	}
	message->m_conn = open->handle;
	message->m_nFlags =
		lane == Lane::Reliable ? k_nSteamNetworkingSend_ReliableNoNagle : k_nSteamNetworkingSend_UnreliableNoNagle;
	message->m_idxLane = lane == Lane::Reliable ? kReliableLane : kUnreliableLane;
	// The library owns the message from here, a failed one included. A failure is a negative EResult.
	int64 result = 0;
	SteamNetworkingSockets()->SendMessages(1, &message, &result, true);
	if (lane != Lane::Reliable) {
		return;
	}
	if (result == -static_cast<int64>(k_EResultLimitExceeded)) {
		// The Lane has lost a Message, so the connection can't go on. The peer learns of it from the close.
		SteamNetworkingSockets()
			->CloseConnection(open->handle, k_ESteamNetConnectionEnd_App_Generic, kOverflowReason, false);
		open->failed = kOverflowReason;
	}
	else if (result > 0) {
		open->unacknowledged += static_cast<int>(payload.size());
		if (!open->unanswered) {
			open->unanswered = SteamNetworkingUtils()->GetLocalTimestamp();
		}
	}
}

void GnsTransport::Disconnect(const ConnectionId connection, const std::string_view reason) {
	impl->Close(connection, reason);
}

std::size_t GnsTransport::LargestMessage(const ConnectionId connection, const Lane lane) const {
	if (impl->Find(connection) == nullptr) {
		return 0;
	}
	return lane == Lane::Reliable ? kLargestReliable : kLargestUnreliable;
}

std::size_t GnsTransport::Unacknowledged(const ConnectionId connection) const {
	const Impl::Connection* open = impl->Open(connection);
	return open == nullptr ? 0 : static_cast<std::size_t>(UnacknowledgedBytes(open->handle));
}

std::optional<std::string> GnsTransport::RemoteAddress(const ConnectionId connection) const {
	const Impl::Connection* found = impl->Find(connection);
	return found == nullptr ? std::nullopt : found->address;
}

// The library has no "last heard" to ask for, so this is what shows the peer's machine answering: a Message of theirs,
// stamped as it arrived, or an acknowledgement of ours. Both happen on the library's own thread, whatever the peer's
// game loop is doing.
//
// Only time in which an answer was due counts, so that a stall at both ends, as when both load a Level, isn't silence.
// Empty would leave that to the module, which hears only the peer's game loop and would drop one end's long load.
std::optional<std::chrono::microseconds> GnsTransport::SilentFor(const ConnectionId connection) const {
	const Impl::Connection* open = impl->Open(connection);
	if (open == nullptr) {
		return std::nullopt;
	}
	if (!open->unanswered) {
		return std::chrono::microseconds{0};
	}
	const auto silent = SteamNetworkingUtils()->GetLocalTimestamp() - std::max(*open->unanswered, open->heard);
	return std::chrono::microseconds{std::max<SteamNetworkingMicroseconds>(silent, 0)};
}

std::vector<TransportEvent> GnsTransport::Poll() {
	impl->ended.clear();
	SteamNetworkingSockets()->RunCallbacks();
	std::vector<TransportEvent> events;

	if (impl->listener) {
		for (const HSteamNetConnection handle : impl->listener->TakeAccepted()) {
			SteamNetworkingSockets()->ConfigureConnectionLanes(handle, kLaneCount, nullptr, nullptr);
			SteamNetConnectionInfo_t info{};
			SteamNetworkingSockets()->GetConnectionInfo(handle, &info);
			const ConnectionId id = NextConnectionId();
			Impl::Connection& connection = impl->connections[id];
			connection.handle = handle;
			Impl::Opened(connection, info, SteamNetworkingUtils()->GetLocalTimestamp());
			events.emplace_back(Accepted{id});
		}
	}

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

void RegisterGnsTransport(const flecs::world& world) {
	const auto settingsOf = [](const NetworkSettings& settings) {
		return GnsSettings{
			.silence = std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::duration<float>(settings.silenceSeconds)
			),
		};
	};
	const auto asTransport = [](
								 std::expected<std::unique_ptr<GnsTransport>, std::string> made
							 ) -> std::expected<std::shared_ptr<ITransport>, std::string> {
		if (!made) {
			return std::unexpected(std::move(made.error()));
		}
		return std::shared_ptr<ITransport>(std::move(*made));
	};
	RegisterTransportAdapter(
		world,
		{
			// A signaling URL is another Transport's. Anything else is a plain address.
			.takes = [](const std::string_view address) { return address.find("://") == std::string_view::npos; },
			.connect =
				[settingsOf, asTransport](const std::string_view /*address*/, const NetworkSettings& settings) {
					return asTransport(GnsTransport::MakeConnectingEnd(settingsOf(settings)));
				},
			.listen = [settingsOf, asTransport](const HostOptions& options, const NetworkSettings& settings)
				-> std::expected<std::shared_ptr<ITransport>, std::string> {
				if (!options.port) {
					return nullptr;
				}
				return asTransport(
					GnsTransport::MakeListeningEnd(*options.port, options.bindAddress, settingsOf(settings))
				);
			},
		}
	);
}

} // namespace engine::networking
