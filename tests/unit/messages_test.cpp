#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine_world.hpp"

using engine::networking::Client;
using engine::networking::LocalClient;
using engine::networking::MessageTarget;
using engine::networking::NetworkSettings;
using engine::networking::RegisterMessage;
using engine::networking::SendToAll;
using engine::networking::SendToClient;
using engine::networking::SendToServer;

namespace {

struct Chat {
	std::string text;
};

// A Command to take the item the Message is addressed to.
struct Take {};

struct Wave {};

test_support::EngineWorld NetworkedWorld() {
	return test_support::EngineWorld{".", [](engine::EngineContext& ctx) {
										 ctx.GetModuleRegistry().Import(*ctx.GetWorld(), "networking");
										 ctx.GetWorld()->component<Chat>().member(&Chat::text, "text");
										 ctx.GetWorld()->component<Take>();
										 ctx.GetWorld()->component<Wave>();
									 }};
}

TEST(Messages, TheLocalClientsCommandsAndTheServersMessagesReachTheirHandlers) {
	auto w = NetworkedWorld();
	flecs::world& world = w.World();

	std::vector<std::string> heard;
	std::vector<flecs::entity_t> senders;
	int waves = 0;
	int taken = 0;
	ASSERT_TRUE(
		RegisterMessage<Chat>(
			world,
			{.onServer =
				 [&](const flecs::world& stage, const flecs::entity client, const Chat& chat, const MessageTarget&) {
					 EXPECT_TRUE(client.has<LocalClient>() && client.has<Client>());
					 senders.push_back(client.id());
					 heard.push_back("server:" + chat.text);
					 SendToAll(stage, Chat{"all " + chat.text});
					 SendToClient(client, Chat{"you " + chat.text});
				 },
			 .onClient = [&](const flecs::world&,
							 const Chat& chat,
							 const MessageTarget&) { heard.push_back("client:" + chat.text); }}
		)
	);
	// Only the first of two Clients' requests for one item may succeed: the second handler sees what the first did.
	ASSERT_TRUE(
		RegisterMessage<Take>(
			world,
			{.onServer = [&](const flecs::world&, flecs::entity, const Take&, const MessageTarget& target) {
				if (target.entity && target.entity.is_alive()) {
					++taken;
					target.entity.destruct();
				}
			}}
		)
	);
	ASSERT_TRUE(
		RegisterMessage<Wave>(world, {.onClient = [&](const flecs::world& stage, const Wave&, const MessageTarget&) {
								  ++waves;
								  stage.entity("Spawned");
							  }})
	);

	const flecs::entity item = world.entity("Item");
	SendToServer(world, Chat{"a"}); // before the first Frame, so before the Local Client exists
	SendToServer(world, Chat{"b"});
	SendToServer(world, Take{}, item);
	SendToServer(world, Take{}, item);
	SendToAll(world, Wave{});
	EXPECT_TRUE(heard.empty()) << "a handler ran outside a Tick";

	w.Step();
	// In the order received. What the handlers sent waits for the next Tick.
	EXPECT_EQ(heard, (std::vector<std::string>{"server:a", "server:b"}));
	EXPECT_EQ(taken, 1);
	EXPECT_EQ(waves, 1);
	EXPECT_TRUE(world.lookup("Spawned"));

	heard.clear();
	w.Step();
	EXPECT_EQ(heard, (std::vector<std::string>{"client:all a", "client:you a", "client:all b", "client:you b"}));
	EXPECT_EQ(senders.size(), 2U);
	EXPECT_EQ(world.count<LocalClient>(), 1);
}

TEST(Messages, NoHandlerRunsWhileAnOfflineGameIsPaused) {
	auto w = NetworkedWorld();
	flecs::world& world = w.World();
	int handled = 0;
	ASSERT_TRUE(
		RegisterMessage<Chat>(
			world,
			{.onServer = [&](const flecs::world&, flecs::entity, const Chat&, const MessageTarget&) { ++handled; }}
		)
	);
	w.Step();

	world.add<engine::ecs::Paused>();
	SendToServer(world, Chat{"hi"});
	w.Step(5);
	EXPECT_EQ(handled, 0);

	world.remove<engine::ecs::Paused>();
	w.Step();
	EXPECT_EQ(handled, 1);
}

TEST(Messages, ALocalClientTurnedOffInSetupIsNeverSeen) {
	auto w = NetworkedWorld();
	flecs::world& world = w.World();
	world.get_mut<NetworkSettings>().localClient = false;
	int seen = 0;
	world.observer().with<Client>().event(flecs::OnAdd).each([&seen](flecs::entity) { ++seen; });
	int handled = 0;
	ASSERT_TRUE(
		RegisterMessage<Chat>(
			world,
			{.onServer = [&](const flecs::world&, flecs::entity, const Chat&, const MessageTarget&) { ++handled; }}
		)
	);

	SendToServer(world, Chat{"from nobody"});
	w.Step(3);

	EXPECT_EQ(seen, 0);
	EXPECT_EQ(world.count<Client>(), 0);
	EXPECT_EQ(handled, 0);
}

struct GameplayScene {};
struct ResultsScene {};

// A menu, so its fixed step leaves the gameplay systems out.
class ResultsMenu : public engine::scene::SceneBase {
public:
	void InitializePipeline(const flecs::world& world) override {
		BuildPipelines(world, {.excluded_tag = world.id<engine::ecs::GameScene>(), .pausable = false});
	}
};

TEST(Messages, ASceneSwitchFromAHandlerTakesOverFromThatTickOn) {
	auto w = NetworkedWorld();
	flecs::world& world = w.World();
	engine::scene::RegisterScene<GameplayScene>(world, std::make_shared<engine::scene::SceneBase>());
	engine::scene::RegisterScene<ResultsScene>(world, std::make_shared<ResultsMenu>());
	engine::scene::ActivateScene<GameplayScene>(world);
	ASSERT_TRUE(
		RegisterMessage<Wave>(world, {.onClient = [](const flecs::world& stage, const Wave&, const MessageTarget&) {
								  engine::scene::ActivateScene<ResultsScene>(stage);
							  }})
	);

	// Which simulation ran in which Tick. Sent in the first Tick, the Message is handled in the second.
	std::vector<std::string> ran;
	const auto tick = [](const flecs::world& stage) { return stage.get<engine::fixed_step::FixedStepState>().tick; };
	world.system("Gameplay")
		.kind(flecs::OnUpdate)
		.run([&](flecs::iter& it) {
			ran.push_back("gameplay " + std::to_string(tick(it.world())));
			if (tick(it.world()) == 0) {
				SendToAll(it.stage(), Wave{});
			}
			while (it.next()) {}
		})
		.add<engine::ecs::FixedStep>()
		.add<engine::ecs::GameScene>();
	world.system("Results")
		.kind(flecs::OnUpdate)
		.run([&](flecs::iter& it) {
			ran.push_back("results " + std::to_string(tick(it.world())));
			while (it.next()) {}
		})
		.add<engine::ecs::FixedStep>()
		.add<engine::ecs::MenuScene>();

	w.Step(1, 4.0F * test_support::kFrameSeconds);

	EXPECT_EQ(ran, (std::vector<std::string>{"gameplay 0", "results 1", "results 2", "results 3"}));
}

struct Holder {
	std::string name;
	flecs::entity owner;
};
struct Unlisted {
	int value{0};
};
struct Nested {
	Unlisted inner;
};
struct Bag {
	std::set<int> seen;
};
struct Late {
	int value{0};
};

TEST(Messages, ATypeAMessageCannotCarryFailsAtRegistrationNamingTheField) {
	auto w = NetworkedWorld();
	flecs::world& world = w.World();
	world.component<Holder>().member(&Holder::name, "name").member(&Holder::owner, "owner");
	world.component<Unlisted>();
	world.component<Nested>().member(&Nested::inner, "inner");
	engine::ecs::RegisterSet<int>(world);
	world.component<Bag>().member(&Bag::seen, "seen");
	world.component<Late>().member(&Late::value, "value");

	const auto error = [](const std::expected<void, std::string>& result) {
		return result ? std::string{} : result.error();
	};
	EXPECT_NE(error(RegisterMessage<Holder>(world)).find("field 'owner' is an entity"), std::string::npos);
	EXPECT_NE(error(RegisterMessage<Nested>(world)).find("field 'inner' has no reflection"), std::string::npos);
	EXPECT_NE(error(RegisterMessage<Bag>(world)).find("field 'seen' is a read-only container"), std::string::npos);
	EXPECT_NE(error(RegisterMessage<Unlisted>(world)).find("no reflection"), std::string::npos);

	ASSERT_TRUE(RegisterMessage<Chat>(world));
	EXPECT_FALSE(RegisterMessage<Chat>(world)) << "one handler set per type";
	SendToServer(world, Chat{"seals the registry"});
	EXPECT_NE(error(RegisterMessage<Late>(world)).find("after the first Message"), std::string::npos);
}

} // namespace
