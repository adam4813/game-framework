// The WebRTC Transport over loopback, with signaling wired by hand in memory: the shared Transport checks, and what only
// it promises. A raw libdatachannel peer plays the ones that don't keep to the rules.

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>
#include <rtc/rtc.hpp>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <tlhelp32.h>
#else
#include <filesystem>
#endif

#include "engine/engine.hpp"
#include "engine/networking/networking.hpp"
#include "engine/networking/webrtc/webrtc_transport.hpp"
#include "transport_contract.hpp"

namespace engine::networking {
namespace {

using namespace std::chrono_literals;

// A signaling service in memory: one listening end, and a connecting end for each Client.
class MemorySignaling {
	using Queue = std::vector<SignalEvent>;
	struct Queues {
		Queue toServer;
		// The Client that now holds each number.
		std::map<SignalPeer, std::shared_ptr<Queue>> toClients;
		// How often the listening end was finished with each.
		std::map<SignalPeer, int> finished;
	};

	class End final : public ISignaling {
	public:
		End(std::shared_ptr<Queues> queues, const SignalPeer client, std::shared_ptr<Queue> inbox) :
				queues(std::move(queues)), client(client), inbox(std::move(inbox)) {}

		void Send(const SignalPeer peer, const SignalDescription& description) override { Pass(peer, description); }
		void Send(const SignalPeer peer, const SignalCandidate& candidate) override { Pass(peer, candidate); }

		std::vector<SignalEvent> Poll() override { return std::exchange(client == 0 ? queues->toServer : *inbox, {}); }

		void Finished(const SignalPeer peer) override {
			if (client == 0) {
				++queues->finished[peer];
			}
		}

	private:
		template<typename Message>
		void Pass(const SignalPeer peer, const Message& message) {
			if (client == 0) {
				queues->toClients[peer]->push_back({.peer = 0, .what = message});
			}
			else {
				queues->toServer.push_back({.peer = client, .what = message});
			}
		}

		std::shared_ptr<Queues> queues;
		SignalPeer client;            // 0 for the listening end
		std::shared_ptr<Queue> inbox; // a Client's
	};

public:
	std::shared_ptr<ISignaling> Server() { return std::make_shared<End>(queues, 0, nullptr); }
	std::shared_ptr<ISignaling> Client() { return Client(++clients); }
	// A Client under a number of the caller's choosing, as signaling that starts over hands one out again.
	std::shared_ptr<ISignaling> Client(const SignalPeer number) {
		const auto inbox = std::make_shared<Queue>(Queue{{.what = SignalIceServers{}}});
		queues->toClients[number] = inbox;
		return std::make_shared<End>(queues, number, inbox);
	}
	[[nodiscard]] int TimesFinished(const SignalPeer number) const { return queues->finished[number]; }

private:
	std::shared_ptr<Queues> queues = std::make_shared<Queues>();
	SignalPeer clients{0};
};

// Another signaling, with what arrives through it changed on the way.
class Tampered final : public ISignaling {
public:
	Tampered(std::shared_ptr<ISignaling> inner, std::function<void(std::vector<SignalEvent>&)> change) :
			inner(std::move(inner)), change(std::move(change)) {}

	void Send(const SignalPeer peer, const SignalDescription& description) override { inner->Send(peer, description); }
	void Send(const SignalPeer peer, const SignalCandidate& candidate) override { inner->Send(peer, candidate); }
	std::vector<SignalEvent> Poll() override {
		auto events = inner->Poll();
		change(events);
		return events;
	}
	void Finished(const SignalPeer peer) override { inner->Finished(peer); }

private:
	std::shared_ptr<ISignaling> inner;
	std::function<void(std::vector<SignalEvent>&)> change;
};

// Threads in this process, where there is a way to count them.
std::optional<std::size_t> ThreadCount() {
#if defined(_WIN32)
	const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
	THREADENTRY32 entry{.dwSize = sizeof(THREADENTRY32)};
	std::size_t count = 0;
	for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
		count += entry.th32OwnerProcessID == GetCurrentProcessId() ? 1U : 0U;
	}
	CloseHandle(snapshot);
	return count;
#elif defined(__linux__)
	std::size_t count = 0;
	for ([[maybe_unused]] const auto& task : std::filesystem::directory_iterator("/proc/self/task")) {
		++count;
	}
	return count;
#else
	return std::nullopt;
#endif
}

// Loopback only, so that no firewall asks about it.
WebRtcSettings Loopback() { return {.bindAddress = "127.0.0.1"}; }

class WebRtcFixture : public checks::TransportFixture {
public:
	// A check fills the queue with twice this.
	static constexpr std::size_t kSendQueueBytes = std::size_t{8} * 1024 * 1024;

	static WebRtcSettings Settings() {
		WebRtcSettings settings = Loopback();
		settings.sendQueueBytes = kSendQueueBytes;
		return settings;
	}

	std::unique_ptr<ITransport> MakeListeningEnd() override {
		return WebRtcTransport::MakeListeningEnd(signaling.Server(), Settings());
	}
	std::unique_ptr<ITransport> MakeConnectingEnd() override {
		return WebRtcTransport::MakeConnectingEnd(signaling.Client(), Settings());
	}
	std::string Address() override { return "signaled"; }
	std::size_t SendQueueBytes() const override { return kSendQueueBytes; }

private:
	MemorySignaling signaling;
};

bool PumpUntil(const std::function<bool()>& met, const std::chrono::milliseconds limit = 20s) {
	const auto deadline = std::chrono::steady_clock::now() + limit;
	while (!met()) {
		if (std::chrono::steady_clock::now() > deadline) {
			return false;
		}
		std::this_thread::sleep_for(1ms);
	}
	return true;
}

// One end and what its polls have returned.
struct Polled {
	std::unique_ptr<WebRtcTransport> transport;
	std::vector<TransportEvent> events;

	void Poll() {
		for (auto& event : transport->Poll()) {
			events.push_back(std::move(event));
		}
	}

	template<typename Event>
	const Event* First() const {
		for (const auto& event : events) {
			if (const auto* match = std::get_if<Event>(&event)) {
				return match;
			}
		}
		return nullptr;
	}

	std::size_t ReceivedBytes() const {
		std::size_t bytes = 0;
		for (const auto& event : events) {
			if (const auto* received = std::get_if<Received>(&event)) {
				bytes += received->payload.size();
			}
		}
		return bytes;
	}
};

// A listening end and one connection to it, both open.
struct Joined {
	Polled server;
	Polled client;
	ConnectionId serverSide{};
	ConnectionId clientSide{};
};

Joined JoinedPair(const WebRtcSettings& settings = Loopback()) {
	MemorySignaling signaling;
	Joined joined;
	joined.server.transport = WebRtcTransport::MakeListeningEnd(signaling.Server(), settings);
	joined.client.transport = WebRtcTransport::MakeConnectingEnd(signaling.Client(), settings);
	joined.clientSide = joined.client.transport->Connect({}).value();
	EXPECT_TRUE(PumpUntil([&] {
		joined.server.Poll();
		joined.client.Poll();
		return joined.server.First<Accepted>() != nullptr && joined.client.First<Connected>() != nullptr;
	}));
	if (const auto* accepted = joined.server.First<Accepted>()) {
		joined.serverSide = accepted->connection;
	}
	joined.server.events.clear();
	joined.client.events.clear();
	return joined;
}

// A Client made straight from the library, to do what the adapter never would.
class RawPeer {
public:
	// `claimedLimit` replaces the largest Message the other end says it takes, so the library lets this one send more.
	explicit RawPeer(
		std::shared_ptr<ISignaling> signaling,
		const std::size_t ownLimit = std::size_t{4} * 1024 * 1024,
		const std::size_t claimedLimit = 0
	) : signaling(std::move(signaling)), claimedLimit(claimedLimit) {
		rtc::Configuration configuration;
		configuration.bindAddress = "127.0.0.1";
		configuration.maxMessageSize = ownLimit;
		connection = std::make_shared<rtc::PeerConnection>(configuration);
		connection->onLocalDescription([this](const rtc::Description& description) {
			const std::lock_guard lock(mutex);
			descriptions.push_back({.kind = description.typeString(), .sdp = std::string(description)});
		});
		connection->onLocalCandidate([this](const rtc::Candidate& candidate) {
			const std::lock_guard lock(mutex);
			candidates.push_back({.candidate = candidate.candidate(), .mid = candidate.mid()});
		});
		for (std::uint16_t lane = 0; lane < 2; ++lane) {
			rtc::DataChannelInit init;
			init.negotiated = true;
			init.id = lane;
			lanes[lane] = connection->createDataChannel(lane == 0 ? "reliable" : "unreliable", init);
		}
	}

	~RawPeer() {
		connection->resetCallbacks();
		for (const auto& lane : lanes) {
			lane->resetCallbacks();
		}
	}

	void Pump() {
		const std::lock_guard lock(mutex);
		for (const auto& description : std::exchange(descriptions, {})) {
			signaling->Send(0, description);
		}
		for (const auto& candidate : std::exchange(candidates, {})) {
			signaling->Send(0, candidate);
		}
		for (auto& event : signaling->Poll()) {
			if (auto* description = std::get_if<SignalDescription>(&event.what)) {
				if (claimedLimit != 0) {
					const std::string name = "a=max-message-size:";
					const auto at = description->sdp.find(name);
					ASSERT_NE(at, std::string::npos);
					const auto start = at + name.size();
					const auto length = description->sdp.find_first_not_of("0123456789", start) - start;
					description->sdp.replace(start, length, std::to_string(claimedLimit));
				}
				connection->setRemoteDescription(rtc::Description(description->sdp, description->kind));
			}
			else if (const auto* candidate = std::get_if<SignalCandidate>(&event.what)) {
				connection->addRemoteCandidate(rtc::Candidate(candidate->candidate, candidate->mid));
			}
		}
	}

	bool Open() const { return lanes[0]->isOpen() && lanes[1]->isOpen(); }

	std::shared_ptr<rtc::PeerConnection> connection;
	std::shared_ptr<rtc::DataChannel> lanes[2];

private:
	std::shared_ptr<ISignaling> signaling;
	std::size_t claimedLimit;
	std::mutex mutex;
	std::vector<SignalDescription> descriptions;
	std::vector<SignalCandidate> candidates;
};

// A listening end with a raw peer connected to it.
struct WithRawPeer {
	MemorySignaling signaling;
	Polled server;
	std::unique_ptr<RawPeer> peer;
	ConnectionId serverSide{};

	explicit WithRawPeer(
		const WebRtcSettings& settings = Loopback(),
		const std::size_t ownLimit = std::size_t{4} * 1024 * 1024,
		const std::size_t claimedLimit = 0
	) {
		server.transport = WebRtcTransport::MakeListeningEnd(signaling.Server(), settings);
		peer = std::make_unique<RawPeer>(signaling.Client(), ownLimit, claimedLimit);
		EXPECT_TRUE(Until([this] { return peer->Open() && server.First<Accepted>() != nullptr; }));
		if (const auto* accepted = server.First<Accepted>()) {
			serverSide = accepted->connection;
		}
		server.events.clear();
	}

	bool Until(const std::function<bool()>& met) {
		return PumpUntil([&] {
			peer->Pump();
			server.Poll();
			return met();
		});
	}
};

// A peer whose machine stops: the channels stay, and nothing on it answers.
TEST(WebRtcTransport, APeerThatStopsAnsweringIsNoticedAfterTheSilenceSetting) {
	WebRtcSettings settings = Loopback();
	settings.silence = 2s;
	WithRawPeer stopped(settings);
	const auto start = std::chrono::steady_clock::now();
	ASSERT_TRUE(stopped.Until([&] { return stopped.server.First<Disconnected>() != nullptr; }));
	const auto took = std::chrono::steady_clock::now() - start;
	EXPECT_GT(took, 1800ms);
	EXPECT_LT(took, 5s);
}

// As during a long Level load: the peer's game loop stands still for longer than the silence setting, and its library
// still answers. So does an end that stood still itself.
TEST(WebRtcTransport, APeerWhoseLoopIsBlockedStillCountsAsHeard) {
	WebRtcSettings settings = Loopback();
	settings.silence = 1s;
	Joined joined = JoinedPair(settings);
	EXPECT_TRUE(joined.server.transport->RemoteAddress(joined.serverSide).value_or("").starts_with("127.0.0.1:"));

	const auto blockedFor = [](Polled& running, const ConnectionId connection) {
		const auto start = std::chrono::steady_clock::now();
		while (std::chrono::steady_clock::now() - start < 3s) {
			running.Poll();
			const auto silent = running.transport->SilentFor(connection);
			ASSERT_TRUE(silent);
			ASSERT_LT(*silent, 500ms);
			std::this_thread::sleep_for(20ms);
		}
	};
	blockedFor(joined.server, joined.serverSide);
	// The one that stood still, on waking.
	blockedFor(joined.client, joined.clientSide);
	joined.server.Poll();
	EXPECT_EQ(joined.server.First<Disconnected>(), nullptr);
	EXPECT_EQ(joined.client.First<Disconnected>(), nullptr);
}

TEST(WebRtcTransport, AnOversizedMessageEndsTheConnectionAndIsNeverDelivered) {
	struct Case {
		std::size_t lane;
		std::size_t size;
	};
	// One byte over each Lane's largest, and one so long that the library cuts it short.
	for (const Case test :
		 {Case{0, kWebRtcLargestReliable + 1},
		  Case{0, std::size_t{1024} * 1024},
		  Case{1, kWebRtcLargestUnreliable + 1}}) {
		SCOPED_TRACE(std::to_string(test.size) + " bytes on Lane " + std::to_string(test.lane));
		WithRawPeer raw(Loopback(), std::size_t{4} * 1024 * 1024, std::size_t{4} * 1024 * 1024);
		// The largest is accepted.
		raw.peer->lanes[0]->send(rtc::binary(kWebRtcLargestReliable));
		ASSERT_TRUE(raw.Until([&] { return raw.server.ReceivedBytes() == kWebRtcLargestReliable; }));
		raw.server.events.clear();

		// An unreliable one may be lost, so it is sent until the connection ends.
		ASSERT_TRUE(raw.Until([&] {
			try {
				raw.peer->lanes[test.lane]->send(rtc::binary(test.size));
			}
			catch (const std::exception&) {
				// The refusal has closed the channel.
			}
			return raw.server.First<Disconnected>() != nullptr;
		}));
		EXPECT_EQ(raw.server.ReceivedBytes(), 0U);
		EXPECT_EQ(raw.server.First<Disconnected>()->reason, "it sent a Message that is too large");
	}
}

TEST(WebRtcTransport, ReliableMessagesFitWhatThePeerSaysItTakes) {
	WithRawPeer raw(Loopback(), 64 * 1024);
	EXPECT_EQ(raw.server.transport->LargestMessage(raw.serverSide, Lane::Reliable), 64U * 1024);
	EXPECT_EQ(raw.server.transport->LargestMessage(raw.serverSide, Lane::Unreliable), kWebRtcLargestUnreliable);
}

TEST(WebRtcTransport, APeerThatOpensAChannelOfItsOwnIsRefused) {
	WithRawPeer raw;
	const auto third = raw.peer->connection->createDataChannel("third");
	EXPECT_TRUE(raw.Until([&] { return raw.server.First<Disconnected>() != nullptr; }));
}

TEST(WebRtcTransport, AFloodIntoAServerThatDoesntPollStaysWithinItsQueue) {
	Joined joined = JoinedPair();
	// The unreliable Lane drops its oldest and goes on.
	const std::vector<std::byte> small(1000);
	for (int i = 0; i < 2000; ++i) {
		joined.client.transport->Send(joined.clientSide, Lane::Unreliable, small);
	}
	std::this_thread::sleep_for(1s);
	joined.server.Poll();
	EXPECT_GT(joined.server.ReceivedBytes(), 0U);
	EXPECT_LE(joined.server.ReceivedBytes(), 256U * 1024);
	EXPECT_EQ(joined.server.First<Disconnected>(), nullptr);
	joined.server.events.clear();

	// The reliable Lane can't drop, so the connection ends, at both ends.
	const std::vector<std::byte> large(64 * 1024);
	for (std::size_t sent = 0; sent < 3 * kWebRtcServerReceiveQueueBytes; sent += large.size()) {
		joined.client.transport->Send(joined.clientSide, Lane::Reliable, large);
	}
	std::this_thread::sleep_for(1s);
	joined.server.Poll();
	ASSERT_NE(joined.server.First<Disconnected>(), nullptr);
	EXPECT_LE(joined.server.ReceivedBytes(), kWebRtcServerReceiveQueueBytes);
	ASSERT_TRUE(PumpUntil([&] {
		joined.client.Poll();
		return joined.client.First<Disconnected>() != nullptr;
	}));
	EXPECT_EQ(joined.client.First<Disconnected>()->reason, "too much was waiting to be received");
}

// The library's threads call into an end until it is gone: ends are destroyed at every stage of connecting, with
// Messages on the way in both directions.
TEST(WebRtcTransport, AnEndCanBeDestroyedAtAnyStageOfConnecting) {
	MemorySignaling signaling;
	const std::vector<std::byte> message(900);
	Polled lasting{.transport = WebRtcTransport::MakeListeningEnd(signaling.Server(), Loopback()), .events = {}};
	int stillConnecting = 0;
	int open = 0;
	constexpr int kRounds = 300;
	for (int round = 0; round < kRounds; ++round) {
		auto other = std::make_unique<Polled>();
		Polled short_lived{
			.transport = WebRtcTransport::MakeListeningEnd(signaling.Server(), Loopback()),
			.events = {}
		};
		// Every third round the listening end is the one to go, and the Client's signaling reaches only that one.
		const bool dropServer = round % 3 == 0;
		Polled& server = dropServer ? short_lived : lasting;
		other->transport = WebRtcTransport::MakeConnectingEnd(signaling.Client(), Loopback());
		const ConnectionId client = other->transport->Connect({}).value();

		// From no polls at all to well past open.
		const int polls = round % 50;
		ConnectionId accepted{};
		for (int poll = 0; poll < polls; ++poll) {
			server.Poll();
			other->Poll();
			if (const auto* event = server.First<Accepted>()) {
				accepted = event->connection;
				server.events.clear();
			}
			for (int i = 0; i < 8; ++i) {
				other->transport->Send(client, Lane::Reliable, message);
				other->transport->Send(client, Lane::Unreliable, message);
				server.transport->Send(accepted, Lane::Reliable, message);
			}
			// Spun rather than slept: Windows sleeps 15 ms at the least, which is past the whole of connecting.
			const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds{100 * (round % 7)};
			while (std::chrono::steady_clock::now() < until) {
				std::this_thread::yield();
			}
		}
		++(accepted == ConnectionId{} ? stillConnecting : open);
		server.events.clear();
		if (dropServer) {
			short_lived.transport.reset();
			other->Poll();
			other.reset();
		}
		else {
			other.reset();
			server.Poll();
		}
	}
	EXPECT_GT(stillConnecting, kRounds / 10);
	EXPECT_GT(open, kRounds / 10);
}

TEST(WebRtcTransport, SignalingThatFailsOrNeverAnswersEndsTheAttempt) {
	struct Failing final : ISignaling {
		std::vector<SignalEvent> events;
		void Send(SignalPeer, const SignalDescription&) override {}
		void Send(SignalPeer, const SignalCandidate&) override {}
		std::vector<SignalEvent> Poll() override { return std::exchange(events, {}); }
	};
	const auto reasonOf = [](std::vector<SignalEvent> events) {
		auto signaling = std::make_shared<Failing>();
		signaling->events = std::move(events);
		WebRtcSettings settings = Loopback();
		settings.setupTimeout = 200ms;
		Polled end{.transport = WebRtcTransport::MakeConnectingEnd(std::move(signaling), settings), .events = {}};
		EXPECT_TRUE(end.transport->Connect({}).has_value());
		EXPECT_TRUE(PumpUntil([&] {
			end.Poll();
			return end.First<Disconnected>() != nullptr;
		}));
		const auto* gone = end.First<Disconnected>();
		return gone != nullptr ? gone->reason : std::string{};
	};
	EXPECT_EQ(
		reasonOf({{.what = SignalError{.code = "code_not_found", .message = "no Server has that code"}}}),
		"no Server has that code"
	);
	EXPECT_EQ(reasonOf({}), "signaling didn't answer in time");
	EXPECT_EQ(reasonOf({{.what = SignalIceServers{}}}), "the peer didn't answer in time");
}

// Signaling numbers its Clients from 1 again with a new code, so a number can come back while its first holder plays
// on.
TEST(WebRtcTransport, AClientUnderAReusedSignalingNumberConnects) {
	MemorySignaling signaling;
	Polled server{.transport = WebRtcTransport::MakeListeningEnd(signaling.Server(), Loopback()), .events = {}};
	const auto join = [&] {
		Polled client{.transport = WebRtcTransport::MakeConnectingEnd(signaling.Client(1), Loopback()), .events = {}};
		EXPECT_TRUE(client.transport->Connect({}).has_value());
		server.events.clear();
		EXPECT_TRUE(PumpUntil(
			[&] {
				server.Poll();
				client.Poll();
				return client.First<Connected>() != nullptr && server.First<Accepted>() != nullptr;
			},
			5s
		));
		return client;
	};
	const Polled first = join();
	ASSERT_NE(server.First<Accepted>(), nullptr);
	const ConnectionId firstAtServer = server.First<Accepted>()->connection;
	const Polled second = join();
	// Ending the first says nothing more about the number, which is the second's now.
	server.transport->Disconnect(firstAtServer, "left");
	EXPECT_EQ(signaling.TimesFinished(1), 2);
}

// libdatachannel looks each host name up on a thread of its own, so what a peer may make it look up is bounded.
TEST(WebRtcTransport, ThePeersHostNameCandidatesStartFewLookups) {
	if (!ThreadCount()) {
		GTEST_SKIP() << "no way to count threads here";
	}
	// With the description of `kind` come 100 candidates inside it and 200 behind it, all host names.
	const auto flooded = [](std::shared_ptr<ISignaling> inner, const std::string& kind) {
		return std::make_shared<Tampered>(std::move(inner), [kind](std::vector<SignalEvent>& events) {
			for (std::size_t at = 0; at < events.size(); ++at) {
				auto* description = std::get_if<SignalDescription>(&events[at].what);
				if (description == nullptr || description->kind != kind) {
					continue;
				}
				const auto name = [&kind](const int i) {
					return "candidate:1 1 UDP 2122317823 " + kind + std::to_string(i) + ".local 5000 typ host";
				};
				for (int i = 0; i < 100; ++i) {
					description->sdp += "a=" + name(i) + "\r\n";
				}
				const SignalPeer peer = events[at].peer;
				for (int i = 100; i < 300; ++i) {
					events.push_back({.peer = peer, .what = SignalCandidate{.candidate = name(i), .mid = "0"}});
				}
				return;
			}
		});
	};
	const Joined warmUp = JoinedPair(); // the library's own threads are all running after this
	const auto mostThreadsStarted = [&](const std::string& floodedKind) {
		MemorySignaling signaling;
		auto toServer = signaling.Server();
		auto toClient = signaling.Client();
		(floodedKind == "offer" ? toServer : toClient) =
			flooded(floodedKind == "offer" ? toServer : toClient, floodedKind);
		Polled server{.transport = WebRtcTransport::MakeListeningEnd(toServer, Loopback()), .events = {}};
		Polled client{.transport = WebRtcTransport::MakeConnectingEnd(toClient, Loopback()), .events = {}};
		EXPECT_TRUE(client.transport->Connect({}).has_value());
		const std::size_t before = *ThreadCount();
		std::size_t most = before;
		EXPECT_TRUE(PumpUntil([&] {
			server.Poll();
			most = std::max(most, *ThreadCount());
			client.Poll();
			most = std::max(most, *ThreadCount());
			return client.First<Connected>() != nullptr;
		}));
		return most - before;
	};
	// A listening end looks up a few `.local` names and no others; a connecting end no more than its candidates' cap.
	EXPECT_LE(mostThreadsStarted("offer"), 12U);
	EXPECT_LE(mostThreadsStarted("answer"), 40U);
}

TEST(WebRtcTransport, APeerThatTakesLessThanAnUnreliableMessageIsRefused) {
	WebRtcSettings settings = Loopback();
	settings.silence = 1s;
	MemorySignaling signaling;
	Polled server{.transport = WebRtcTransport::MakeListeningEnd(signaling.Server(), settings), .events = {}};
	RawPeer tiny(signaling.Client(), 64);
	bool opened = false;
	EXPECT_TRUE(PumpUntil(
		[&] {
			tiny.Pump();
			server.Poll();
			opened = opened || tiny.Open();
			return tiny.lanes[0]->isClosed();
		},
		5s
	));
	EXPECT_EQ(server.First<Accepted>(), nullptr);
}

// A world that hosts or joins, stepped in real time.
struct World {
	std::unique_ptr<EngineContext> context = std::make_unique<EngineContext>();
	flecs::world& world = *context->GetWorld();

	World() { context->GetModuleRegistry().Import(world, "networking"); }

	void Step() const { fixed_step::RunFrame(world, 0.005F); }
	[[nodiscard]] const NetworkStatus& Status() const { return world.get<NetworkStatus>(); }
};

TEST(WebRtcTransport, OneServerTakesAWebRtcClientAndAnInMemoryOne) {
	MemorySignaling signaling;
	const World server;
	const World browser;
	const World other;
	server.world.get_mut<NetworkSettings>().localClient = false;
	const auto memory = std::make_shared<InMemoryTransport>();
	Host(server.world, {.transports = {WebRtcTransport::MakeListeningEnd(signaling.Server(), Loopback()), memory}});
	const auto stepAll = [&](const std::function<bool()>& met) {
		return PumpUntil([&] {
			server.Step();
			browser.Step();
			other.Step();
			return met();
		});
	};
	Join(
		browser.world,
		JoinTarget{std::shared_ptr<ITransport>(WebRtcTransport::MakeConnectingEnd(signaling.Client(), Loopback()))}
	);
	Join(other.world, JoinTarget{std::shared_ptr<ITransport>(memory->MakeConnectingEnd())});
	ASSERT_TRUE(stepAll([&] {
		return browser.Status().progress == JoinProgress::Joined && other.Status().progress == JoinProgress::Joined;
	})) << browser.Status().failureText;
	EXPECT_EQ(server.world.count<Client>(), 2);

	Leave(browser.world);
	EXPECT_TRUE(stepAll([&] { return server.world.count<Client>() == 1; }));
}

// Both ends are told of each other, and nothing either could be reached by gets through.
TEST(WebRtcTransport, AJoinWithNoWayThroughFailsAsNoRouteBeforeTheJoinTimesOut) {
	const auto unreachable = [](std::shared_ptr<ISignaling> inner) {
		return std::make_shared<Tampered>(std::move(inner), [](std::vector<SignalEvent>& events) {
			std::erase_if(events, [](const SignalEvent& event) {
				return std::holds_alternative<SignalCandidate>(event.what);
			});
			for (SignalEvent& event : events) {
				if (auto* description = std::get_if<SignalDescription>(&event.what)) {
					for (auto at = description->sdp.find("a=candidate:"); at != std::string::npos;
						 at = description->sdp.find("a=candidate:")) {
						description->sdp.erase(at, description->sdp.find('\n', at) + 1 - at);
					}
				}
			}
		});
	};
	MemorySignaling signaling;
	const World server;
	const World client;
	server.world.get_mut<NetworkSettings>().localClient = false;
	WebRtcSettings settings = Loopback();
	settings.setupTimeout = 1s;
	Host(server.world, {.transports = {WebRtcTransport::MakeListeningEnd(unreachable(signaling.Server()), settings)}});
	Join(
		client.world,
		JoinTarget{
			std::shared_ptr<ITransport>(WebRtcTransport::MakeConnectingEnd(unreachable(signaling.Client()), settings))
		}
	);
	ASSERT_TRUE(PumpUntil([&] {
		server.Step();
		client.Step();
		return client.Status().failure != NetworkFailure::None;
	}));
	EXPECT_EQ(client.Status().failure, NetworkFailure::NoRoute) << client.Status().failureText;
}

// What signaling says of a failed join reaches the game: the kind to tell the player, and the code behind it.
TEST(WebRtcTransport, ASignalingErrorFailsTheJoinWithItsReasonAndCode) {
	struct Refusing final : ISignaling {
		std::vector<SignalEvent> events;
		void Send(SignalPeer, const SignalDescription&) override {}
		void Send(SignalPeer, const SignalCandidate&) override {}
		std::vector<SignalEvent> Poll() override { return std::exchange(events, {}); }
	};
	const std::pair<const char*, NetworkFailure> cases[] = {
		{"code_not_found", NetworkFailure::CodeNotFound},
		{"wrong_game", NetworkFailure::CodeNotFound},
		{"server_not_responding", NetworkFailure::ServerNotResponding},
		{"outdated_version", NetworkFailure::OutdatedGame},
		{"rate_limited", NetworkFailure::ServiceUnreachable},
		{"", NetworkFailure::ServiceUnreachable}, // the socket failed
	};
	for (const auto& [code, failure] : cases) {
		SCOPED_TRACE(code);
		auto signaling = std::make_shared<Refusing>();
		signaling->events = {{.what = SignalError{.code = code, .message = "refused"}}};
		const World client;
		Join(
			client.world,
			JoinTarget{std::shared_ptr<ITransport>(WebRtcTransport::MakeConnectingEnd(signaling, Loopback()))}
		);
		ASSERT_TRUE(PumpUntil([&] {
			client.Step();
			return client.Status().failure != NetworkFailure::None;
		}));
		EXPECT_EQ(client.Status().failure, failure);
		EXPECT_EQ(client.Status().failureCode, code);
	}
}

} // namespace

namespace checks {

ADD_TO_TRANSPORT_CONTRACT(WebRtc, WebRtcFixture);

} // namespace checks
} // namespace engine::networking
