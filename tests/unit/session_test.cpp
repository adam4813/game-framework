// Sessions in whole worlds: hosting, joining, what a joiner is refused for and what a Session changes. Only the public
// test library, as a game would use it.

#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine_testing/networking/network_test_worlds.hpp"

using engine::fixed_step::FixedStepConfig;
using engine_testing::NetworkTestSettings;
using engine_testing::NetworkTestWorlds;
namespace networking = engine::networking;
using networking::Client;
using networking::JoinProgress;
using networking::LocalClient;
using networking::NetworkFailure;
using networking::NetworkStatus;

namespace {

struct Name {
	std::string value;
};
struct Say {
	std::string text;
};
struct Said {
	std::string text;
};
struct Extra {};

// What a world's chat window shows.
struct ChatLog {
	std::vector<std::string> lines;
};

// Ticks the Server's simulation has run.
struct Simulated {
	int ticks{0};
};

// The game: chat, a body per joiner, and an accept function that turns "mallory" away and lets a returning player
// take over from their old Client.
void Game(engine::EngineContext& context) {
	flecs::world& world = *context.GetWorld();
	world.component<Name>().member(&Name::value, "value");
	world.component<Say>().member(&Say::text, "text");
	world.component<Said>().member(&Said::text, "text");
	world.component<ChatLog>();
	world.component<Simulated>();
	world.set<ChatLog>({});
	world.set<Simulated>({});

	networking::RegisterJoinData<Name>(
		world,
		[](const flecs::world& stage,
		   const Name& name,
		   const std::optional<std::string>&) -> std::expected<void, std::string> {
			if (name.value == "mallory") {
				return std::unexpected("not you");
			}
			stage.each([&name](const flecs::entity client, const Name& other) {
				if (client.has<Client>() && other.value == name.value) {
					networking::Kick(client, "you came back");
				}
			});
			return {};
		}
	);
	EXPECT_TRUE(
		networking::RegisterMessage<Say>(
			world,
			{.onServer = [](const flecs::world& stage,
							const flecs::entity client,
							const Say& say,
							const networking::MessageTarget&) {
				const auto* name = client.try_get<Name>();
				networking::SendToAll(stage, Said{(name ? name->value : "host") + ": " + say.text});
			}}
		)
	);
	EXPECT_TRUE(
		networking::RegisterMessage<Said>(
			world,
			{.onClient = [](const flecs::world& stage, const Said& said, const networking::MessageTarget&) {
				stage.get_mut<ChatLog>().lines.push_back(said.text);
			}}
		)
	);

	world.observer().with<Client>().event(flecs::OnAdd).each([](const flecs::entity client) {
		if (const auto* name = client.try_get<Name>()) {
			client.add<networking::Controls>(client.world().entity(("Body of " + name->value).c_str()));
			networking::SendToClient(client, Said{"welcome " + name->value});
		}
	});
	world.system("Simulate")
		.kind(flecs::OnUpdate)
		.run([](flecs::iter& it) {
			++it.world().get_mut<Simulated>().ticks;
			while (it.next()) {}
		})
		.add<engine::ecs::FixedStep>()
		.add<engine::ecs::ServerOnly>();
}

const NetworkStatus& Status(const flecs::world& world) { return world.get<NetworkStatus>(); }

const std::vector<std::string>& Lines(const flecs::world& world) { return world.get<ChatLog>().lines; }

bool Joined(const flecs::world& world) { return Status(world).progress == JoinProgress::Joined; }

bool Failed(const flecs::world& world) { return Status(world).failure != NetworkFailure::None; }

// A world a join has left as it was: still a Server playing its own game.
void ExpectUntouched(const flecs::world& world) {
	EXPECT_EQ(Status(world).role, networking::NetworkRole::Server);
	EXPECT_EQ(Status(world).progress, JoinProgress::None);
	EXPECT_EQ(world.count<LocalClient>(), 1);
	EXPECT_FALSE(world.get<FixedStepConfig>().run_while_paused);
}

struct Network {
	const char* name;
	networking::MessageEncoding encoding;
	networking::ConditionerSettings conditioner;
};

class Sessions : public testing::TestWithParam<Network> {};

TEST_P(Sessions, TwoRemoteClientsJoinARunningOfflineGameAndChat) {
	NetworkTestWorlds worlds{Game, {.network = GetParam().conditioner}};
	flecs::world& server = worlds.Server();
	server.get_mut<FixedStepConfig>().tick_rate = 30;
	server.get_mut<networking::NetworkSettings>().level = "Arena";
	const flecs::entity crate = server.entity("Crate").set<Name>({"crate"});
	worlds.Step(5);
	const flecs::entity local = server.query_builder<>().with<LocalClient>().build().first();

	worlds.Host({.encoding = GetParam().encoding});
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	flecs::world& bob = worlds.AddRemoteClient(Name{"bob"});

	// The world is already a Remote Client when its status first says joined.
	bool wasRemoteWhenJoined = false;
	ann.observer<const NetworkStatus>().event(flecs::OnSet).each([&](const NetworkStatus& status) {
		if (status.progress == JoinProgress::Joined) {
			wasRemoteWhenJoined = status.role == networking::NetworkRole::RemoteClient;
		}
	});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann) && Joined(bob); }));
	EXPECT_TRUE(wasRemoteWhenJoined);

	EXPECT_TRUE(Status(server).hosting);
	EXPECT_EQ(server.count<Client>(), 3);
	EXPECT_TRUE(local.is_alive() && local.has<LocalClient>());
	EXPECT_TRUE(crate.is_alive() && crate.get<Name>().value == "crate");
	server.each([&](const flecs::entity client, const Name& name) {
		if (client.has<Client>()) {
			EXPECT_EQ(client.target<networking::Controls>(), server.lookup(("Body of " + name.value).c_str()));
		}
	});
	for (const flecs::world* client : {&ann, &bob}) {
		EXPECT_EQ(Status(*client).role, networking::NetworkRole::RemoteClient);
		EXPECT_EQ(Status(*client).level, "Arena");
		EXPECT_EQ(client->count<LocalClient>(), 0);
		EXPECT_EQ(client->get<FixedStepConfig>().tick_rate, 30);
	}
	const int simulatedAtJoin = ann.get<Simulated>().ticks;

	networking::ReportLevelReady(ann, Status(ann).level);
	networking::SendToServer(ann, Say{"hi"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Lines(bob).size() >= 2; }));
	networking::SendToServer(server, Say{"hello"});
	ASSERT_TRUE(worlds.StepUntil([&] {
		return Lines(server).size() >= 2 && Lines(ann).size() >= 3 && Lines(bob).size() >= 3;
	}));

	EXPECT_EQ(Lines(ann), (std::vector<std::string>{"welcome ann", "ann: hi", "host: hello"}));
	EXPECT_EQ(Lines(bob), (std::vector<std::string>{"welcome bob", "ann: hi", "host: hello"}));
	EXPECT_EQ(Lines(server), (std::vector<std::string>{"ann: hi", "host: hello"}));
	EXPECT_EQ(ann.get<Simulated>().ticks, simulatedAtJoin) << "a Remote Client ran the Server's simulation";

	// A Client that goes is forgotten.
	worlds.Remove(bob);
	ASSERT_TRUE(worlds.StepUntil([&] { return server.count<Client>() == 2; }));
}

INSTANTIATE_TEST_SUITE_P(
	Networks,
	Sessions,
	testing::Values(
		Network{"Binary", networking::MessageEncoding::Binary, {}},
		Network{
			"JsonOverABadNetwork",
			networking::MessageEncoding::Json,
			{.lag = std::chrono::milliseconds{100}, .jitter = std::chrono::milliseconds{40}, .lossPercent = 10.0F}
		}
	),
	[](const auto& info) { return info.param.name; }
);

TEST(Session, AFailedRefusedOrTimedOutJoinChangesOnlyTheStatus) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	server.get_mut<networking::NetworkSettings>().version = "2";
	const auto addClient = [&]() -> flecs::world& {
		flecs::world& world = worlds.AddWorld();
		world.get_mut<networking::NetworkSettings>().version = "2";
		return world;
	};

	flecs::world& lost = addClient();
	networking::Join(lost, "nowhere", Name{"ann"});
	worlds.Step();
	EXPECT_EQ(Status(lost).failure, NetworkFailure::NoRoute);
	ExpectUntouched(lost);

	// Nobody answers until the Server hosts: the join gives up after 20 seconds of the test clock.
	flecs::world& early = addClient();
	networking::Join(early, worlds.Connection());
	worlds.Step(19 * 60);
	EXPECT_EQ(Status(early).progress, JoinProgress::Joining);
	EXPECT_EQ(early.count<LocalClient>(), 1);
	ASSERT_TRUE(worlds.StepUntil([&] { return Failed(early); }, 2 * 60));
	EXPECT_EQ(Status(early).failure, NetworkFailure::ServerNotResponding);
	ExpectUntouched(early);

	worlds.Host();
	worlds.Step(2);
	const auto refused = [&](flecs::world& world, const Name& name) {
		networking::Join(world, worlds.Connection(), name);
		EXPECT_TRUE(worlds.StepUntil([&] { return Failed(world); }));
		EXPECT_EQ(Status(world).failure, NetworkFailure::Refused);
		ExpectUntouched(world);
		return Status(world).failureText;
	};

	EXPECT_EQ(refused(addClient(), {"mallory"}), "not you");

	flecs::world& otherVersion = addClient();
	otherVersion.get_mut<networking::NetworkSettings>().version = "1";
	EXPECT_NE(refused(otherVersion, {"ann"}).find("different version"), std::string::npos);

	flecs::world& otherMessages = addClient();
	otherMessages.component<Extra>();
	ASSERT_TRUE(networking::RegisterMessage<Extra>(otherMessages));
	EXPECT_NE(refused(otherMessages, {"ann"}).find("different version"), std::string::npos);
	EXPECT_EQ(server.count<Client>(), 1);

	// A later Join clears the failure.
	otherVersion.get_mut<networking::NetworkSettings>().version = "2";
	networking::Join(otherVersion, worlds.Connection(), Name{"ann"});
	worlds.Step();
	EXPECT_EQ(Status(otherVersion).failure, NetworkFailure::None);
}

TEST(Session, TheAcceptFunctionRunsBeforeTheClientLimit) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host({.maxClients = 2}); // the Local Client and one more
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));

	// The function's own reason wins over a full Server, and it is the Server that is full for anyone else.
	flecs::world& mallory = worlds.AddRemoteClient(Name{"mallory"});
	flecs::world& bob = worlds.AddRemoteClient(Name{"bob"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Failed(mallory) && Failed(bob); }));
	EXPECT_EQ(Status(mallory).failureText, "not you");
	EXPECT_NE(Status(bob).failureText.find("full"), std::string::npos);

	// It kicked ann's old Client, so the seat is free for ann's return.
	flecs::world& annAgain = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(annAgain) && !Joined(ann); }));
	EXPECT_EQ(server.count<Client>(), 2);
}

TEST(Session, HostOrJoinWhileHostingOrJoinedChangesNothing) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host();
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));

	worlds.Host({.maxClients = 1});
	networking::Join(server, worlds.Connection(), Name{"me"});
	networking::Host(ann, {.transports = {std::make_shared<networking::InMemoryTransport>()}});
	networking::Join(ann, "nowhere");
	worlds.Step(5);

	EXPECT_TRUE(Status(server).hosting);
	EXPECT_EQ(Status(server).progress, JoinProgress::None);
	EXPECT_EQ(Status(server).failure, NetworkFailure::None);
	EXPECT_EQ(server.count<Client>(), 2);
	EXPECT_FALSE(Status(ann).hosting);
	EXPECT_TRUE(Joined(ann));
	EXPECT_EQ(Status(ann).failure, NetworkFailure::None);
	// The refused Host didn't lower the limit.
	flecs::world& bob = worlds.AddRemoteClient(Name{"bob"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(bob); }));
}

TEST(Session, APauseMenuDoesntStopASharedTickAndTheGamesSettingComesBack) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	server.get_mut<FixedStepConfig>().tick_rate = 30;
	server.add<engine::ecs::Paused>();
	worlds.Step(10);
	EXPECT_EQ(server.get<Simulated>().ticks, 0);

	worlds.Host();
	worlds.Step(10);
	EXPECT_GT(server.get<Simulated>().ticks, 0);

	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));
	EXPECT_TRUE(ann.get<FixedStepConfig>().run_while_paused);
	EXPECT_EQ(ann.get<FixedStepConfig>().tick_rate, 30);

	worlds.RemoveServer();
	ASSERT_TRUE(worlds.StepUntil([&] { return !Joined(ann); }));
	EXPECT_FALSE(ann.get<FixedStepConfig>().run_while_paused);
	EXPECT_EQ(ann.get<FixedStepConfig>().tick_rate, 60);
}

TEST(Session, AnAddressPicksARegisteredAdapter) {
	NetworkTestWorlds worlds{Game};
	const auto listener = std::make_shared<networking::InMemoryTransport>();
	const auto takes = [](const std::string_view address) { return address.starts_with("memory:"); };
	networking::RegisterTransportAdapter(
		worlds.Server(),
		{.takes = takes,
		 .listen = [listener](const networking::HostOptions&, const networking::NetworkSettings&)
			 -> std::expected<std::shared_ptr<networking::ITransport>, std::string> { return listener; }}
	);
	networking::Host(worlds.Server());
	flecs::world& ann = worlds.AddWorld();
	networking::RegisterTransportAdapter(
		ann,
		{.takes = takes,
		 .connect = [listener](std::string_view, const networking::NetworkSettings&)
			 -> std::expected<std::shared_ptr<networking::ITransport>, std::string> {
			 return std::shared_ptr<networking::ITransport>(listener->MakeConnectingEnd());
		 }}
	);

	networking::Join(ann, "memory:server", Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));
}

} // namespace
