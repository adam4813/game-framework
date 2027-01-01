// How Sessions end, in whole worlds: leaving, kicks, silence, loss, bad Messages, closing and Level changes. It uses
// the public test library, and its own Transport ends where a test has to break a connection.

#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "engine/app/stop.hpp"
#include "engine_testing/networking/network_test_worlds.hpp"

using engine_testing::NetworkTestWorlds;
namespace networking = engine::networking;
namespace ecs = engine::ecs;
using networking::Client;
using networking::Controls;
using networking::JoinProgress;
using networking::LocalClient;
using networking::NetworkFailure;
using networking::NetworkRole;
using networking::NetworkStatus;

namespace {

using namespace std::chrono_literals;

struct Name {
	std::string value;
};
struct Say {
	std::string text;
};

// What the game saw as a Client was removed.
struct Departure {
	std::string name;
	NetworkFailure kind;
	std::string text;
	bool bodyThere;
};

struct GameLog {
	std::vector<Departure> departures;
	// The Level the status named as each Message arrived.
	std::vector<std::string> heard;
	int serverTicks{0};
	int remoteTicks{0};
};

// A body is spawned for each joiner. A "keeper" keeps theirs; "paddle" and "puck" take over what the Level holds.
void Game(engine::EngineContext& context) {
	flecs::world& world = *context.GetWorld();
	world.component<Name>().member(&Name::value, "value");
	world.component<Say>().member(&Say::text, "text");
	world.component<GameLog>();
	world.set<GameLog>({});

	networking::RegisterJoinData<Name>(
		world,
		[](const flecs::world& stage,
		   const Name& name,
		   const std::optional<std::string>&) -> std::expected<void, std::string> {
			if (name.value == "careless") {
				// A lookup that finds nothing, and an entity that was never set.
				networking::Kick(stage.lookup("no such client"), "gone");
				networking::Kick(flecs::entity{}, "gone");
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
			{.onClient = [](const flecs::world& stage, const Say&, const networking::MessageTarget&) {
				stage.get_mut<GameLog>().heard.push_back(stage.get<NetworkStatus>().level);
			}}
		)
	);

	world.observer().with<Client>().event(flecs::OnAdd).each([](const flecs::entity client) {
		const auto* name = client.try_get<Name>();
		if (name == nullptr) {
			return;
		}
		const flecs::world stage = client.world();
		flecs::entity body;
		if (name->value == "paddle" || name->value == "puck") {
			body = stage.lookup(name->value == "paddle" ? "Paddle" : "Puck");
		}
		else {
			body = stage.entity(("Body of " + name->value).c_str());
		}
		client.add<Controls>(body);
	});
	world.observer().with<Client>().event(flecs::OnRemove).each([](const flecs::entity client) {
		const auto* name = client.try_get<Name>();
		const auto* end = client.try_get<networking::SessionEnd>();
		const flecs::entity body = client.target<Controls>();
		const std::string who = name != nullptr ? name->value : "";
		client.world().get_mut<GameLog>().departures.push_back(
			{.name = who,
			 .kind = end != nullptr ? end->kind : NetworkFailure::None,
			 .text = end != nullptr ? end->text : "",
			 .bodyThere = body && body.is_alive()}
		);
		if (who == "keeper") {
			client.remove<Controls>(flecs::Wildcard);
		}
	});

	const auto count = [&world](const char* system, int GameLog::* ticks) {
		return world.system(system).kind(flecs::OnUpdate).run([ticks](flecs::iter& it) {
			++(it.world().get_mut<GameLog>().*ticks);
			while (it.next()) {}
		});
	};
	count("ServerTick", &GameLog::serverTicks).add<ecs::ServerOnly>();
	count("RemoteTick", &GameLog::remoteTicks).add<ecs::RemoteClientOnly>();
}

const NetworkStatus& Status(const flecs::world& world) { return world.get<NetworkStatus>(); }
const GameLog& Log(const flecs::world& world) { return world.get<GameLog>(); }
bool Joined(const flecs::world& world) { return Status(world).progress == JoinProgress::Joined; }
bool Has(const flecs::world& world, const char* name) { return world.lookup(name).id() != 0; }

flecs::entity ClientNamed(flecs::world& world, const std::string& name) {
	flecs::entity found;
	world.each([&](const flecs::entity client, const Name& other) {
		if (client.has<Client>() && other.value == name) {
			found = client;
		}
	});
	return found;
}

flecs::entity TheLocalClient(flecs::world& world) {
	return world.query_builder<>().with<LocalClient>().build().first();
}

// One end of the in-memory Transport that a test can reach behind the module's back.
class Tap final : public networking::ITransport {
public:
	explicit Tap(std::unique_ptr<networking::InMemoryTransport> end) : inner(std::move(end)) {}

	std::expected<networking::ConnectionId, std::string> Connect(const std::string_view address) override {
		const auto connected = inner->Connect(address);
		connection = connected.value_or(networking::ConnectionId{});
		return connected;
	}
	void Send(
		const networking::ConnectionId to,
		const networking::Lane lane,
		const std::span<const std::byte> payload
	) override {
		inner->Send(to, lane, payload);
	}
	void Disconnect(const networking::ConnectionId from, const std::string_view reason) override {
		inner->Disconnect(from, reason);
	}
	[[nodiscard]] std::size_t
	LargestMessage(const networking::ConnectionId of, const networking::Lane lane) const override {
		return inner->LargestMessage(of, lane);
	}
	std::size_t Unacknowledged(const networking::ConnectionId connection) const override {
		return inner->Unacknowledged(connection);
	}
	[[nodiscard]] std::optional<std::string> RemoteAddress(const networking::ConnectionId of) const override {
		return inner->RemoteAddress(of);
	}
	[[nodiscard]] std::optional<std::chrono::microseconds> SilentFor(const networking::ConnectionId of) const override {
		return inner->SilentFor(of);
	}
	std::vector<networking::TransportEvent> Poll() override {
		auto events = inner->Poll();
		for (const auto& event : events) {
			if (const auto* accepted = std::get_if<networking::Accepted>(&event)) {
				connection = accepted->connection;
			}
		}
		return events;
	}

	// Bytes no build would send, to the latest connection.
	void SendGarbage() {
		constexpr std::array<std::byte, 3> kGarbage{std::byte{0x05}, std::byte{0xff}, std::byte{0xff}};
		inner->Send(connection, networking::Lane::Reliable, kGarbage);
	}

	std::unique_ptr<networking::InMemoryTransport> inner;
	networking::ConnectionId connection{};
};

// A Server with a crate and a paddle from its Level, hosting, with "ann" and then "bob" joined. Ann's connection is
// their own, so a test can break it: `server` listens for ann alone, and bob joins through the test library.
struct Table {
	Table() {
		flecs::world& world = worlds.Server();
		engine::level::LoadLevelFromSource(world, R"({"entities": [{"name": "Crate"}, {"name": "Paddle"}]})");
		server = std::make_shared<Tap>(std::make_unique<networking::InMemoryTransport>());
		worlds.Host({.transports = {server}});
		ann = &worlds.AddWorld();
		annEnd = std::make_shared<Tap>(server->inner->MakeConnectingEnd());
		networking::Join(*ann, {annEnd}, Name{"ann"});
		EXPECT_TRUE(worlds.StepUntil([&] { return Joined(*ann); }));
		bob = &worlds.AddRemoteClient(Name{"bob"});
		EXPECT_TRUE(worlds.StepUntil([&] { return Joined(*bob); }));
	}

	NetworkTestWorlds worlds{Game};
	std::shared_ptr<Tap> server;
	std::shared_ptr<Tap> annEnd;
	flecs::world* ann{nullptr};
	flecs::world* bob{nullptr};
};

struct Ending {
	const char* name;
	std::function<void(Table&)> end;
	// How ann's Session ended, as the Server's game saw it and as ann's world shows it.
	NetworkFailure atServer;
	NetworkFailure atClient;
	const char* text; // null: not checked
	bool closesServer{false};
};

void PrintTo(const Ending& ending, std::ostream* out) { *out << ending.name; }

class Endings : public testing::TestWithParam<Ending> {};

TEST_P(Endings, LeavesBothSidesKnownWithAReason) {
	const Ending& ending = GetParam();
	Table table;
	flecs::world& server = table.worlds.Server();
	flecs::world& ann = *table.ann;
	const flecs::entity local = TheLocalClient(server);

	ending.end(table);
	ASSERT_TRUE(table.worlds.StepUntil([&] { return !Joined(ann) && ClientNamed(server, "ann").id() == 0; }, 20 * 60));
	table.worlds.Step(5);

	// The Server: the game saw why while the body was there, and the spawned body went with the Client.
	ASSERT_FALSE(Log(server).departures.empty());
	const auto& departures = Log(server).departures;
	const auto left = std::ranges::find(departures, "ann", &Departure::name);
	ASSERT_NE(left, departures.end());
	EXPECT_EQ(left->kind, ending.atServer);
	EXPECT_TRUE(left->bodyThere);
	if (ending.text != nullptr) {
		EXPECT_EQ(left->text, ending.text);
	}
	EXPECT_FALSE(Has(server, "Body of ann"));
	EXPECT_TRUE(Has(server, "Crate"));
	EXPECT_TRUE(local.is_alive() && local.has<LocalClient>());
	EXPECT_EQ(Status(server).hosting, !ending.closesServer);
	EXPECT_EQ(server.count<Client>(), ending.closesServer ? 1 : 2);
	EXPECT_EQ(Has(server, "Body of bob"), !ending.closesServer);

	// The Client.
	EXPECT_EQ(Status(ann).failure, ending.atClient);
	EXPECT_EQ(Status(ann).progress, JoinProgress::None);
	if (ending.atClient == NetworkFailure::Left) {
		EXPECT_EQ(Status(ann).role, NetworkRole::Server);
		EXPECT_FALSE(Status(ann).frozen);
		EXPECT_EQ(ann.count<LocalClient>(), 1);
	}
	else {
		EXPECT_EQ(Status(ann).role, NetworkRole::RemoteClient);
		EXPECT_TRUE(Status(ann).frozen);
		EXPECT_EQ(ann.count<LocalClient>(), 0);
		EXPECT_FALSE(Status(ann).failureText.empty());
		if (ending.text != nullptr) {
			EXPECT_EQ(Status(ann).failureText, ending.text);
		}
	}
	EXPECT_EQ(Joined(*table.bob), !ending.closesServer);
}

INSTANTIATE_TEST_SUITE_P(
	Kinds,
	Endings,
	testing::Values(
		Ending{"Left", [](Table& t) { networking::Leave(*t.ann); }, NetworkFailure::Left, NetworkFailure::Left, "left"},
		Ending{
			"Kicked",
			[](Table& t) { networking::Kick(ClientNamed(t.worlds.Server(), "ann"), "rude"); },
			NetworkFailure::Kicked,
			NetworkFailure::Kicked,
			"rude"
		},
		Ending{
			"ServerClosed",
			[](Table& t) { networking::Leave(t.worlds.Server()); },
			NetworkFailure::ServerClosed,
			NetworkFailure::ServerClosed,
			"the Server closed",
			true
		},
		Ending{
			"Silent",
			[](Table& t) { t.annEnd->inner->Vanish(); },
			NetworkFailure::Silent,
			NetworkFailure::Silent,
			nullptr
		},
		Ending{
			"BadMessageFromTheClient",
			[](Table& t) { t.annEnd->SendGarbage(); },
			NetworkFailure::BadMessage,
			NetworkFailure::BadMessage,
			nullptr
		},
		Ending{
			"BadMessageFromTheServer",
			[](Table& t) { t.server->SendGarbage(); },
			NetworkFailure::BadMessage,
			NetworkFailure::BadMessage,
			nullptr
		}
	),
	[](const testing::TestParamInfo<Ending>& info) { return info.param.name; }
);

TEST(SessionEnd, ALostServerFreezesTheWorldUntilLeaveOrAJoin) {
	NetworkTestWorlds worlds{Game};
	worlds.Host();
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	flecs::world& bob = worlds.AddRemoteClient(Name{"bob"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann) && Joined(bob); }));

	worlds.RemoveServer();
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(ann).frozen && Status(bob).frozen; }));
	EXPECT_EQ(Status(ann).failure, NetworkFailure::Silent);
	const int server = Log(ann).serverTicks;
	const int remote = Log(ann).remoteTicks;
	worlds.Step(10);
	EXPECT_EQ(Log(ann).serverTicks, server);
	EXPECT_EQ(Log(ann).remoteTicks, remote);

	// A join that fails leaves the picture frozen.
	networking::Join(ann, "nowhere");
	worlds.Step(2);
	EXPECT_EQ(Status(ann).failure, NetworkFailure::NoRoute);
	EXPECT_TRUE(Status(ann).frozen);

	networking::Leave(ann);
	worlds.Step(2);
	EXPECT_EQ(Status(ann).role, NetworkRole::Server);
	EXPECT_FALSE(Status(ann).frozen);
	EXPECT_EQ(ann.count<LocalClient>(), 1);
	EXPECT_GT(Log(ann).serverTicks, server);
	const flecs::entity local = TheLocalClient(ann);
	networking::Leave(ann); // again, with nothing to leave
	worlds.Step(2);
	EXPECT_TRUE(local.is_alive());
	EXPECT_EQ(ann.count<LocalClient>(), 1);
}

TEST(SessionEnd, LeaveThenJoinWorksInOneFrameAndCancelsAJoin) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	worlds.Step(5); // the Server isn't hosting yet, so the join waits
	ASSERT_EQ(Status(ann).progress, JoinProgress::Joining);
	const flecs::entity local = TheLocalClient(ann);

	networking::Leave(ann);
	worlds.Step();
	EXPECT_EQ(Status(ann).progress, JoinProgress::None);
	EXPECT_EQ(Status(ann).failure, NetworkFailure::Left);
	EXPECT_TRUE(local.is_alive());

	worlds.Host();
	networking::Join(ann, worlds.Connection(), Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));

	// The Level's entities are the game's, and may be gone before Leave takes effect.
	ann.entity("Level").child_of(ann.entity("Root"));
	networking::Leave(ann);
	networking::Join(ann, worlds.Connection(), Name{"ann"});
	ann.lookup("Root").destruct();
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann) && server.count<Client>() == 2; }));
	EXPECT_EQ(Status(ann).failure, NetworkFailure::None);
	EXPECT_FALSE(Status(ann).frozen);
}

TEST(SessionEnd, ARemoteClientThatStopsItsProgramHasLeft) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host();
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));

	// The Server goes on running while ann's program waits for the goodbye to arrive.
	ann.get_mut<engine::core::StopSteps>().steps.push_back({.finished = [&server](flecs::world&) {
		engine::fixed_step::RunFrame(server, 1.0F / 60.0F);
		return true;
	}});
	bool wholeAtSave = false;
	engine::StopProgram(ann, [&wholeAtSave](flecs::world& world) {
		wholeAtSave = Status(world).role == NetworkRole::RemoteClient && Joined(world);
	});

	EXPECT_TRUE(wholeAtSave);
	ASSERT_EQ(Log(server).departures.size(), 1U);
	EXPECT_EQ(Log(server).departures.front().kind, NetworkFailure::Left);
}

struct ArenaTag {};

// A Level built in code.
class Arena final : public engine::scene::SceneBase {
public:
	void Load(flecs::world& world) override { world.entity("Paddle"); }
};

TEST(SessionEnd, ALeavingClientsBodyGoesUnlessTheLevelOrTheGameKeepsIt) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	engine::scene::RegisterScene<ArenaTag>(server, std::make_shared<Arena>());
	engine::scene::ActivateScene<ArenaTag>(server);
	engine::level::LoadLevelFromSource(server, R"({"entities": [{"name": "Puck"}]})");
	worlds.Host({.maxClients = 5}); // full with the four below
	flecs::world& paddle = worlds.AddRemoteClient(Name{"paddle"});
	flecs::world& keeper = worlds.AddRemoteClient(Name{"keeper"});
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	flecs::world& puck = worlds.AddRemoteClient(Name{"puck"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(paddle) && Joined(keeper) && Joined(ann) && Joined(puck); }));

	// Returning players take their own seat back on the full Server.
	flecs::world& annAgain = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(annAgain) && Status(ann).frozen; }));
	EXPECT_EQ(Status(ann).failure, NetworkFailure::Kicked);
	EXPECT_EQ(Status(ann).failureText, "you came back");
	EXPECT_EQ(server.count<Client>(), 5);

	networking::Leave(puck);
	networking::Leave(paddle);
	networking::Leave(keeper);
	ASSERT_TRUE(worlds.StepUntil([&] { return server.count<Client>() == 2; }));
	EXPECT_TRUE(Has(server, "Paddle"));
	EXPECT_TRUE(Has(server, "Puck"));
	EXPECT_TRUE(Has(server, "Body of keeper"));
}

TEST(SessionEnd, SilenceEndsASessionButABlockedGameLoopDoesnt) {
	Table table;
	NetworkTestWorlds& worlds = table.worlds;
	flecs::world& server = worlds.Server();
	flecs::world& ann = *table.ann;

	worlds.Step(30 * 60); // nothing to say for longer than the limit
	EXPECT_TRUE(Joined(ann));
	EXPECT_LT(Status(ann).serverSilenceSeconds, 2.0F);

	// A Level load that stops every game loop.
	worlds.Elapse(60s);
	worlds.Step(5);
	EXPECT_TRUE(Joined(ann));
	EXPECT_EQ(server.count<Client>(), 3);

	// Ann's game loop stops while their machine still answers; their Transport says so.
	table.server->inner->HearPeerMachines();
	table.annEnd->inner->Vanish();
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(ann).serverSilenceSeconds > 5.0F; }));
	worlds.Step(10 * 60);
	EXPECT_NE(ClientNamed(server, "ann").id(), 0);
	EXPECT_EQ(Status(ann).failure, NetworkFailure::Silent);
}

TEST(SessionEnd, AServerThatChangesLevelTellsEveryRemoteClient) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	networking::AnnounceLevel(server, "Arena");
	worlds.Host();
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));
	EXPECT_EQ(Status(ann).level, "Arena");
	networking::ReportLevelReady(ann, Status(ann).levelNumber);

	networking::AnnounceLevel(server, "Cave");
	networking::SendToAll(server, Say{"welcome to the cave"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Log(ann).heard.size() == 1; }));
	EXPECT_EQ(Log(ann).heard.front(), "Cave"); // the news of the Level arrives first
	EXPECT_EQ(Status(ann).level, "Cave");
	networking::ReportLevelReady(ann, Status(ann).levelNumber);
	worlds.Step(5);
	EXPECT_TRUE(Joined(ann));
}

TEST(SessionEnd, KickingNoEntityLeavesAJoinerBeingAccepted) {
	NetworkTestWorlds worlds{Game};
	worlds.Host();
	flecs::world& careless = worlds.AddRemoteClient(Name{"careless"});
	EXPECT_TRUE(worlds.StepUntil([&] { return Joined(careless); }, 120));
}

TEST(SessionEnd, LeavingThroughTheTestLibraryIsLeft) {
	NetworkTestWorlds worlds{Game};
	worlds.Host();
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));

	networking::Leave(ann);
	worlds.Step(10);

	ASSERT_EQ(Log(worlds.Server()).departures.size(), 1U);
	EXPECT_EQ(Log(worlds.Server()).departures.front().kind, NetworkFailure::Left);
}

TEST(SessionEnd, AServerThatLeavesLetsGoOfTheTransportsItWasGiven) {
	NetworkTestWorlds worlds{Game};
	auto listening = std::make_shared<networking::InMemoryTransport>();
	const std::weak_ptr<networking::InMemoryTransport> held = listening;
	std::shared_ptr<networking::ITransport> late = listening->MakeConnectingEnd();
	networking::Host(worlds.Server(), {.transports = {std::move(listening)}});
	worlds.Step(3);

	networking::Leave(worlds.Server());
	worlds.Step(3);

	EXPECT_TRUE(held.expired());
	flecs::world& ann = worlds.AddWorld();
	networking::Join(ann, {std::move(late)}, Name{"ann"});
	worlds.Step(5);
	EXPECT_EQ(Status(ann).failure, NetworkFailure::ServerNotResponding);
}

struct SquareTag {};

// Places a wall and a prefab, and spawns a body for each Client.
struct Square final : engine::scene::SceneBase {
	void Load(flecs::world& world) override {
		world.entity("Wall");
		world.prefab("Mould");
		std::vector<flecs::entity> clients;
		world.query_builder<>().with<Client>().build().each([&clients](const flecs::entity client) {
			clients.push_back(client);
		});
		for (const flecs::entity client : clients) {
			if (const auto* name = client.try_get<Name>()) {
				client.add<Controls>(world.entity(("Spawned for " + name->value).c_str()));
			}
		}
	}
};

TEST(SessionEnd, ABodySpawnedForAClientAsTheLevelLoadsGoesWithThem) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	engine::scene::RegisterScene<SquareTag>(server, std::make_shared<Square>());
	worlds.Host();
	flecs::world& ann = worlds.AddRemoteClient(Name{"ann"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(ann); }));
	engine::scene::ActivateScene<SquareTag>(server);
	worlds.Step(2);
	ASSERT_TRUE(Has(server, "Spawned for ann"));
	EXPECT_TRUE(server.lookup("Wall").has<ecs::LevelEntity>());
	EXPECT_FALSE(server.lookup("Mould").has<ecs::LevelEntity>());

	networking::Leave(ann);
	worlds.Step(5);

	EXPECT_FALSE(Has(server, "Spawned for ann"));
	EXPECT_TRUE(Has(server, "Wall"));
}

} // namespace
