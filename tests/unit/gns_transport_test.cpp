// The GameNetworkingSockets Transport over UDP on loopback: the shared Transport checks, and what only it promises.

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>
#include <steam/steamnetworkingsockets.h>

#include "engine/engine.hpp"
#include "engine/networking/gns/address.hpp"
#include "engine/networking/gns/gns_transport.hpp"
#include "engine/networking/networking.hpp"
#include "free_udp_port.hpp"
#include "transport_contract.hpp"

namespace engine::networking {
namespace {

using namespace std::chrono_literals;

// A listening end on a free loopback port. Loopback, so that no firewall asks about it.
std::pair<std::unique_ptr<GnsTransport>, std::uint16_t> Listen(const GnsSettings& settings = {}) {
	for (int attempt = 0; attempt < 10; ++attempt) {
		const std::uint16_t port = test_support::FreeUdpPort();
		if (auto end = GnsTransport::MakeListeningEnd(port, "127.0.0.1", settings)) {
			return {std::move(*end), port};
		}
	}
	ADD_FAILURE() << "no UDP port to listen on";
	return {};
}

class GnsFixture : public checks::TransportFixture {
public:
	// A check fills the queue with twice this.
	static constexpr std::size_t kSendQueueBytes = std::size_t{8} * 1024 * 1024;

	std::unique_ptr<ITransport> MakeListeningEnd() override {
		auto [end, listeningOn] = Listen({.sendQueueBytes = kSendQueueBytes});
		port = listeningOn;
		return std::move(end);
	}
	std::unique_ptr<ITransport> MakeConnectingEnd() override {
		auto end = GnsTransport::MakeConnectingEnd({.sendQueueBytes = kSendQueueBytes});
		return end ? std::move(*end) : nullptr;
	}
	std::string Address() override { return "127.0.0.1:" + std::to_string(port); }
	std::size_t SendQueueBytes() const override { return kSendQueueBytes; }

private:
	std::uint16_t port{0};
};

// A listening end and one connection to it, both open.
struct Joined {
	std::unique_ptr<GnsTransport> server;
	std::unique_ptr<GnsTransport> client;
	ConnectionId serverSide{};
	ConnectionId clientSide{};
};

bool PumpUntil(const std::function<bool()>& met) {
	const auto deadline = std::chrono::steady_clock::now() + 20s;
	while (!met()) {
		if (std::chrono::steady_clock::now() > deadline) {
			return false;
		}
		std::this_thread::sleep_for(1ms);
	}
	return true;
}

Joined JoinedPair() {
	auto [server, port] = Listen();
	auto client = GnsTransport::MakeConnectingEnd();
	Joined joined{.server = std::move(server), .client = std::move(*client)};
	joined.clientSide = joined.client->Connect("127.0.0.1:" + std::to_string(port)).value();
	bool connected = false;
	EXPECT_TRUE(PumpUntil([&] {
		for (const auto& event : joined.server->Poll()) {
			if (const auto* accepted = std::get_if<Accepted>(&event)) {
				joined.serverSide = accepted->connection;
			}
		}
		for (const auto& event : joined.client->Poll()) {
			connected = connected || std::holds_alternative<Connected>(event);
		}
		return connected && joined.serverSide != ConnectionId{};
	}));
	return joined;
}

std::size_t ReceivedBytes(const std::vector<TransportEvent>& events) {
	std::size_t bytes = 0;
	for (const auto& event : events) {
		if (const auto* received = std::get_if<Received>(&event)) {
			bytes += received->payload.size();
		}
	}
	return bytes;
}

TEST(GnsTransport, AFloodIntoAServerThatDoesntPollStaysWithinItsQueue) {
	Joined joined = JoinedPair();
	// Three times what the Server's queue holds.
	const std::vector<std::byte> message(16 * 1024);
	constexpr std::size_t kSent = 384;
	for (std::size_t i = 0; i < kSent; ++i) {
		joined.client->Send(joined.clientSide, Lane::Reliable, message);
	}
	// Loopback carries all of it well within this, were there room.
	std::this_thread::sleep_for(1s);

	std::size_t received = ReceivedBytes(joined.server->Poll());
	EXPECT_GT(received, 0U);
	// What arrives while that Poll takes the queue's contents comes on top, hence the second queue's worth.
	EXPECT_LE(received, 2 * kGnsServerReceiveQueueBytes);

	// Held back rather than lost: the sender still has the rest, and it arrives as the Server reads.
	EXPECT_TRUE(PumpUntil([&] {
		received += ReceivedBytes(joined.server->Poll());
		joined.client->Poll();
		return received >= kSent * message.size();
	}));
	EXPECT_EQ(received, kSent * message.size());
}

// As during a long Level load: the peer's game loop stands still, and its machine still answers.
TEST(GnsTransport, APeerWhoseLoopIsBlockedStillCountsAsHeard) {
	Joined joined = JoinedPair();
	const auto start = std::chrono::steady_clock::now();
	while (std::chrono::steady_clock::now() - start < 2s) {
		joined.server->Send(joined.serverSide, Lane::Reliable, checks::Bytes("alive"));
		joined.server->Poll();
		std::this_thread::sleep_for(50ms);
	}
	const auto atServer = joined.server->SilentFor(joined.serverSide);
	ASSERT_TRUE(atServer);
	EXPECT_LT(*atServer, 1s);

	// The blocked end resumes: what arrived meanwhile counts from when it arrived.
	joined.client->Poll();
	const auto atClient = joined.client->SilentFor(joined.clientSide);
	ASSERT_TRUE(atClient);
	EXPECT_LT(*atClient, 1s);
}

TEST(GnsTransport, ALongCloseReasonIsCutBetweenCharacters) {
	Joined joined = JoinedPair();
	const std::string kept(126, 'a');
	joined.server->Disconnect(joined.serverSide, kept + "\xC3\xA9 and more"); // é would end at byte 128 of 127
	std::string reason;
	EXPECT_TRUE(PumpUntil([&] {
		for (const auto& event : joined.client->Poll()) {
			if (const auto* gone = std::get_if<Disconnected>(&event)) {
				reason = gone->reason;
			}
		}
		return !reason.empty();
	}));
	EXPECT_EQ(reason, kept);
}

// Our vcpkg port builds the library with two lanes. Without that, one hostile peer multiplies a Server's receive queue by
// 255. A peer built the same way can't even ask for more, so this checks the build; the receiving side's refusal is the
// library's own.
TEST(GnsTransport, TheLibraryIsBuiltForTwoLanes) {
	const auto started = GnsTransport::MakeConnectingEnd(); // the library runs while an end lives
	ASSERT_TRUE(started);
	HSteamNetConnection first{};
	HSteamNetConnection second{};
	ASSERT_TRUE(SteamNetworkingSockets()->CreateSocketPair(&first, &second, false, nullptr, nullptr));
	EXPECT_EQ(SteamNetworkingSockets()->ConfigureConnectionLanes(first, 2, nullptr, nullptr), k_EResultOK);
	EXPECT_EQ(SteamNetworkingSockets()->ConfigureConnectionLanes(first, 3, nullptr, nullptr), k_EResultInvalidParam);
	SteamNetworkingSockets()->CloseConnection(first, 0, nullptr, false);
	SteamNetworkingSockets()->CloseConnection(second, 0, nullptr, false);
}

TEST(GnsTransport, TheFormsOfAnAddress) {
	const auto split = [](const std::string_view address) -> std::string {
		const auto parts = gns::SplitAddress(address, kGnsDefaultPort);
		return parts ? parts->host + " " + std::to_string(parts->port) : "refused";
	};
	EXPECT_EQ(split("example.com:27900"), "example.com 27900");
	EXPECT_EQ(split("example.com"), "example.com 27800");
	EXPECT_EQ(split("192.168.1.20"), "192.168.1.20 27800");
	EXPECT_EQ(split("[fe80::1]:27900"), "fe80::1 27900");
	EXPECT_EQ(split("[::1]"), "::1 27800");
	EXPECT_EQ(split("::1"), "::1 27800");
	for (const char* bad : {"", ":27800", "host:", "host:0", "host:70000", "host:port", "[::1", "[host]:1", "a b"}) {
		EXPECT_EQ(split(bad), "refused") << bad;
	}
}

// A world that registered the adapter, stepped in real time.
struct World {
	std::unique_ptr<EngineContext> context = std::make_unique<EngineContext>();
	flecs::world& world = *context->GetWorld();

	World() {
		context->GetModuleRegistry().Import(world, "networking");
		RegisterGnsTransport(world);
	}

	void Step() const { fixed_step::RunFrame(world, 0.005F); }
	[[nodiscard]] const NetworkStatus& Status() const { return world.get<NetworkStatus>(); }
};

TEST(GnsTransport, AWorldHostsOnAPortAndAnotherJoinsByNameAndLeaves) {
	const World server;
	const World client;
	server.world.get_mut<NetworkSettings>().localClient = false;
	const std::uint16_t port = test_support::FreeUdpPort();
	Host(server.world, {.port = port, .bindAddress = "127.0.0.1"});
	const auto stepBoth = [&](const std::function<bool()>& met) {
		return PumpUntil([&] {
			server.Step();
			client.Step();
			return met();
		});
	};
	// With the dot it is a name like any other, so it is looked up. Not every machine resolves it (a bare container
	// doesn't), and there the plain one stands in.
	const gns::Lookup dotted("localhost.");
	ASSERT_TRUE(PumpUntil([&] { return dotted.Done(); }));
	Join(client.world, (dotted.Found() ? "localhost.:" : "localhost:") + std::to_string(port));
	ASSERT_TRUE(stepBoth([&] { return client.Status().progress == JoinProgress::Joined; }))
		<< client.Status().failureText;
	EXPECT_EQ(server.world.count<Client>(), 1);

	Leave(client.world);
	EXPECT_TRUE(stepBoth([&] { return server.world.count<Client>() == 0; }));
}

TEST(GnsTransport, ANameThatCantBeFoundFailsTheJoinAsNoRoute) {
	const World client;
	// .invalid is reserved to never resolve.
	Join(client.world, "nowhere.invalid:27900");
	ASSERT_TRUE(PumpUntil([&] {
		client.Step();
		return client.Status().failure != NetworkFailure::None;
	}));
	EXPECT_EQ(client.Status().failure, NetworkFailure::NoRoute);
	EXPECT_EQ(client.Status().failureText, "couldn't find the address of 'nowhere.invalid'");
}

// Both load a Level at once: neither hears the other for longer than the silence setting, and neither was waiting for an
// answer.
TEST(GnsTransport, ASessionSurvivesBothEndsStallingPastTheSilenceSetting) {
	const World server;
	const World client;
	server.world.get_mut<NetworkSettings>().localClient = false;
	for (const World* world : {&server, &client}) {
		world->world.get_mut<NetworkSettings>().silenceSeconds = 1.0F;
	}
	const std::uint16_t port = test_support::FreeUdpPort();
	Host(server.world, {.port = port, .bindAddress = "127.0.0.1"});
	Join(client.world, "127.0.0.1:" + std::to_string(port));
	const auto stepBoth = [&](const std::function<bool()>& met) {
		return PumpUntil([&] {
			server.Step();
			client.Step();
			return met();
		});
	};
	const auto stepFor = [&](const std::chrono::milliseconds time) {
		const auto until = std::chrono::steady_clock::now() + time;
		return stepBoth([&] { return std::chrono::steady_clock::now() >= until; });
	};
	ASSERT_TRUE(stepBoth([&] { return client.Status().progress == JoinProgress::Joined; }))
		<< client.Status().failureText;
	ASSERT_TRUE(stepFor(500ms));
	std::this_thread::sleep_for(1500ms);
	ASSERT_TRUE(stepFor(500ms));
	EXPECT_EQ(server.world.count<Client>(), 1);
	EXPECT_EQ(client.Status().failure, NetworkFailure::None) << client.Status().failureText;
}

} // namespace

namespace checks {

ADD_TO_TRANSPORT_CONTRACT(Gns, GnsFixture);

} // namespace checks
} // namespace engine::networking
