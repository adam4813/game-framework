// Replicated entities in whole worlds: what a Server spawns, moves and destroys, as Remote Clients show it. It uses the
// public test library, and compares only what the worlds show.

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <gtest/gtest.h>

#include "engine_testing/networking/network_test_worlds.hpp"
#include "scoped_default_logger.hpp"

using engine_testing::NetworkTestSettings;
using engine_testing::NetworkTestWorlds;
namespace networking = engine::networking;
namespace spatial = engine::spatial;
namespace physics = engine::physics;
using networking::MessageEncoding;
using networking::NetworkId;
using networking::NetworkIdentity;
using networking::NetworkRole;
using networking::NetworkStatus;
using networking::Replicated;

namespace {

using namespace std::chrono_literals;

// Addressed to an entity, in either direction.
struct Poke {
	int number{0};
};

// The Messages that reached a target, as the world saw them.
struct Pokes {
	struct Heard {
		int number;
		flecs::entity_t entity;
		NetworkId id;
	};
	std::vector<Heard> heard;
};

void Hear(const flecs::world& stage, const Poke& poke, const networking::MessageTarget& target) {
	stage.get_mut<Pokes>().heard.push_back({poke.number, target.entity.id(), target.id});
}

void Prefabs(flecs::world& world) {
	world.prefab("Crate").set<spatial::Transform>({}).add<Replicated>();
	// Not Replicated itself: its instances are tagged one by one.
	world.prefab("Barrel").set<spatial::Transform>({});
	world.prefab("Statue").set<spatial::Transform>({}).add<Replicated>().add<networking::NoMovementReplication>();
	world.prefab("Ball")
		.add<Replicated>()
		.set<spatial::Transform>({})
		.set<physics::CollisionShape>({.type = physics::ShapeType::Sphere, .sphere_radius = 0.5F})
		.set<physics::RigidBody>({.motion_type = physics::MotionType::Dynamic})
		.set<physics::PhysicsVelocity>({});
}

void Game(engine::EngineContext& context) {
	flecs::world& world = *context.GetWorld();
	context.GetModuleRegistry().Import(world, "physics");
	world.component<Poke>().member(&Poke::number, "number");
	world.component<Pokes>();
	world.set<Pokes>({});
	EXPECT_TRUE(
		networking::RegisterMessage<Poke>(
			world,
			{.onServer = [](const flecs::world& stage,
							flecs::entity,
							const Poke& poke,
							const networking::MessageTarget& target) { Hear(stage, poke, target); },
			 .onClient = Hear}
		)
	);
	Prefabs(world);
	// The floor each world has for itself, as a Level would give it.
	world.entity("Floor")
		.set<spatial::Transform>({.position = {0.0F, -0.5F, 0.0F}})
		.set<physics::CollisionShape>({.type = physics::ShapeType::Box, .box_half_extents = {50.0F, 0.5F, 50.0F}})
		.set<physics::RigidBody>({.motion_type = physics::MotionType::Static});
}

flecs::entity Spawn(const flecs::world& world, const char* prefab, const glm::vec3& position) {
	return world.entity()
		.is_a(world.lookup(prefab))
		.set<spatial::Transform>({.position = position, .scale = glm::vec3{1.0F}});
}

const NetworkStatus& Status(const flecs::world& world) { return world.get<NetworkStatus>(); }

bool Joined(const flecs::world& world) { return Status(world).progress == networking::JoinProgress::Joined; }

// What a world shows of one replicated entity.
struct Shown {
	glm::vec3 position;
	glm::quat orientation;
	glm::vec3 scale;
	flecs::entity_t entity;
};

std::map<NetworkId, Shown> Replicas(const flecs::world& world) {
	std::map<NetworkId, Shown> shown;
	world.each([&shown](const flecs::entity e, const NetworkIdentity& identity) {
		const auto& transform = e.get<spatial::WorldTransform>();
		shown[identity.id] = {transform.position, transform.orientation, transform.scale, e.id()};
	});
	return shown;
}

NetworkId IdOf(const flecs::entity entity) { return entity.get<NetworkIdentity>().id; }

// Every replicated entity of the Server, and no other, is in the Client, where the Server has it.
bool Matches(const flecs::world& server, const flecs::world& client, const float tolerance = 0.001F) {
	const auto theirs = Replicas(server);
	const auto ours = Replicas(client);
	return std::ranges::equal(theirs, ours, [tolerance](const auto& a, const auto& b) {
		return a.first == b.first
			   && glm::distance(a.second.position, b.second.position) <= tolerance
			   && std::abs(glm::dot(a.second.orientation, b.second.orientation)) >= 0.9999F
			   && glm::distance(a.second.scale, b.second.scale) <= tolerance;
	});
}

// A Client loads the Level the Server names, here an empty one, and says so.
bool JoinAll(NetworkTestWorlds& worlds, const std::vector<flecs::world*>& clients) {
	if (!worlds.StepUntil([&] {
			return std::ranges::all_of(clients, [](const flecs::world* client) { return Joined(*client); });
		})) {
		return false;
	}
	for (const flecs::world* client : clients) {
		networking::ReportLevelReady(*client, Status(*client).level);
	}
	return true;
}

class Replication : public testing::TestWithParam<MessageEncoding> {};

INSTANTIATE_TEST_SUITE_P(
	Encodings,
	Replication,
	testing::Values(MessageEncoding::Binary, MessageEncoding::Json),
	[](const auto& info) { return info.param == MessageEncoding::Binary ? "Binary" : "Json"; }
);

TEST_P(Replication, SpawnsMovementAndDestructionReachTwoClientsThroughLossAndReordering) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 20}}};
	flecs::world& server = worlds.Server();
	const flecs::entity early = Spawn(server, "Crate", {1.0F, 2.0F, 3.0F});
	worlds.Host({.encoding = GetParam()});
	flecs::world& first = worlds.AddRemoteClient();
	flecs::world& second = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&first, &second}));

	const flecs::entity barrel = Spawn(server, "Barrel", {-4.0F, 0.0F, 0.0F}).add<Replicated>();
	const flecs::entity statue = Spawn(server, "Statue", {7.0F, 0.0F, 0.0F});
	const flecs::entity doomed = Spawn(server, "Crate", {0.0F, 9.0F, 0.0F});
	// Everything moves, turns and changes size, and moves back, while sends are lost and overtake each other.
	for (int frame = 0; frame < 120; ++frame) {
		const float t = static_cast<float>(frame) * 0.1F;
		early.set<spatial::Transform>({.position = {std::sin(t), 2.0F, t}, .rotation = {t, 0.5F * t, -t}});
		barrel.set<spatial::Transform>(
			{.position = {-4.0F, std::abs(std::sin(t)), 0.0F}, .scale = glm::vec3{frame % 40 < 20 ? 1.0F : 2.0F}}
		);
		worlds.Step();
	}
	doomed.destruct();
	// The Statue doesn't send its movement: it stays where its first spawn left it.
	statue.set<spatial::Transform>({.position = {8.0F, 0.0F, 0.0F}});

	const auto settled = [&](const flecs::world& client) {
		auto theirs = Replicas(server);
		const auto ours = Replicas(client);
		theirs.erase(IdOf(statue));
		return ours.size() == theirs.size() + 1 && std::ranges::all_of(theirs, [&ours](const auto& entry) {
				   const auto found = ours.find(entry.first);
				   return found != ours.end()
						  && glm::distance(found->second.position, entry.second.position) < 0.001F
						  && std::abs(glm::dot(found->second.orientation, entry.second.orientation)) > 0.9999F
						  && glm::distance(found->second.scale, entry.second.scale) < 0.001F;
			   });
	};
	EXPECT_TRUE(worlds.StepUntil([&] { return settled(first) && settled(second); }));
	EXPECT_EQ(Replicas(first).size(), 3U);
	EXPECT_EQ(Replicas(first)[IdOf(statue)].position, glm::vec3(0.0F)); // the prefab's
}

TEST_P(Replication, ADynamicBodyReplicatesAndALateOrStalledClientCatchesUp) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host({.encoding = GetParam()});
	flecs::world& early = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&early}));
	const flecs::entity ball = Spawn(server, "Ball", {0.0F, 3.0F, 0.0F});
	const flecs::entity crate = Spawn(server, "Crate", {2.0F, 0.0F, 0.0F});
	worlds.Step(240); // the ball falls and comes to rest
	ASSERT_LT(ball.get<spatial::WorldTransform>().position.y, 0.6F);
	EXPECT_TRUE(Matches(server, early, 0.02F));

	flecs::world& late = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&late}));
	worlds.Step(30);
	EXPECT_TRUE(Matches(server, late, 0.02F));

	crate.set<spatial::Transform>({.position = {5.0F, 1.0F, 0.0F}});
	worlds.Step(10);
	EXPECT_TRUE(Matches(server, late, 0.02F));
}

// A Transport end that can stop carrying anything on the unreliable Lane, either way.
class Deaf final : public networking::ITransport {
public:
	Deaf(std::shared_ptr<networking::ITransport> inner, std::shared_ptr<bool> deaf) :
			inner_(std::move(inner)), deaf_(std::move(deaf)) {}
	std::expected<networking::ConnectionId, std::string> Connect(const std::string_view address) override {
		return inner_->Connect(address);
	}
	void Send(
		const networking::ConnectionId connection,
		const networking::Lane lane,
		const std::span<const std::byte> payload
	) override {
		if (!*deaf_ || lane == networking::Lane::Reliable) {
			inner_->Send(connection, lane, payload);
		}
	}
	void Disconnect(const networking::ConnectionId connection, const std::string_view reason) override {
		inner_->Disconnect(connection, reason);
	}
	std::size_t LargestMessage(const networking::ConnectionId connection, const networking::Lane lane) const override {
		return inner_->LargestMessage(connection, lane);
	}
	std::optional<std::string> RemoteAddress(const networking::ConnectionId connection) const override {
		return inner_->RemoteAddress(connection);
	}
	std::vector<networking::TransportEvent> Poll() override {
		std::vector<networking::TransportEvent> events = inner_->Poll();
		if (*deaf_) {
			std::erase_if(events, [](const networking::TransportEvent& event) {
				const auto* received = std::get_if<networking::Received>(&event);
				return received != nullptr && received->lane == networking::Lane::Unreliable;
			});
		}
		return events;
	}

private:
	std::shared_ptr<networking::ITransport> inner_;
	std::shared_ptr<bool> deaf_;
};

TEST_P(Replication, AClientFurtherBehindThanTheServerRemembersReachesItsState) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	// Enough that a send takes several Messages.
	std::vector<flecs::entity> crates;
	for (int i = 0; i < 150; ++i) {
		crates.push_back(Spawn(server, "Crate", {static_cast<float>(i), 0.0F, 0.0F}));
	}
	worlds.Host({.encoding = GetParam()});
	const auto deaf = std::make_shared<bool>(false);
	flecs::world& client = worlds.AddWorld();
	networking::Join(client, {std::make_shared<Deaf>(worlds.Connection().transport, deaf)});
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	worlds.Step(10);
	ASSERT_TRUE(Matches(server, client));

	*deaf = true;
	for (int frame = 0; frame < 100; ++frame) { // 50 sends
		for (const flecs::entity crate : crates) {
			auto transform = crate.get<spatial::Transform>();
			transform.position.y = static_cast<float>(frame % 7);
			crate.set<spatial::Transform>(transform);
		}
		worlds.Step();
	}
	crates.front().destruct();
	worlds.Step(2);
	EXPECT_FALSE(Matches(server, client));
	*deaf = false;
	EXPECT_TRUE(worlds.StepUntil([&] { return Matches(server, client); }, 30));
}

TEST_P(Replication, AMessageFindsItsEntityOnTheOtherSide) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	const flecs::entity clientsEntity =
		server.query_builder().with<networking::Client>().without<networking::LocalClient>().build().first();
	worlds.Step(3); // the Server hears that the Level is ready

	// Sent the same Frame as the entity is made, and one just before it is destroyed.
	const flecs::entity crate = Spawn(server, "Crate", {1.0F, 0.0F, 0.0F});
	const flecs::entity gone = Spawn(server, "Crate", {2.0F, 0.0F, 0.0F});
	networking::SendToClient(clientsEntity, Poke{1}, crate);
	worlds.Step(5);
	const NetworkId crateId = IdOf(crate);
	const NetworkId goneId = IdOf(gone);
	const flecs::entity_t cratesCopy = Replicas(client)[crateId].entity;
	const flecs::entity_t goneCopy = Replicas(client)[goneId].entity;
	networking::SendToAll(server, Poke{2}, gone);
	gone.destruct();
	worlds.Step(5);
	{
		const auto& heard = client.get<Pokes>().heard;
		ASSERT_EQ(heard.size(), 2U);
		EXPECT_EQ(heard[0].entity, cratesCopy);
		EXPECT_EQ(heard[0].id, crateId);
		EXPECT_EQ(heard[1].entity, goneCopy);
		EXPECT_FALSE(client.is_alive(goneCopy));
	}

	server.get_mut<Pokes>().heard.clear();
	networking::SendToServer(client, Poke{3}, client.entity(cratesCopy));
	networking::SendToServer(client, Poke{4}, goneId);                      // gone
	networking::SendToServer(client, Poke{5}, static_cast<NetworkId>(999)); // never sent
	worlds.Step(5);
	const auto& heard = server.get<Pokes>().heard;
	// The Local Client also heard Poke 2, before.
	ASSERT_EQ(heard.size(), 1U);
	EXPECT_EQ(heard[0].number, 3);
	EXPECT_EQ(heard[0].entity, crate.id());

	// A Client's game may delete what the Server spawned: nothing brings it back, and the rest goes on.
	client.entity(cratesCopy).destruct();
	const flecs::entity other = Spawn(server, "Crate", {3.0F, 0.0F, 0.0F});
	crate.set<spatial::Transform>({.position = {9.0F, 0.0F, 0.0F}});
	networking::SendToClient(clientsEntity, Poke{6}, crate);
	other.set<spatial::Transform>({.position = {4.0F, 0.0F, 0.0F}});
	worlds.Step(10);
	EXPECT_EQ(Replicas(client).size(), 1U);
	EXPECT_EQ(Replicas(client)[IdOf(other)].position.x, 4.0F);
	EXPECT_EQ(client.get<Pokes>().heard.size(), 2U);
	crate.destruct();
	worlds.Step(5);
	EXPECT_TRUE(Matches(server, client));

	networking::Leave(client);
	worlds.Step(5);
	EXPECT_TRUE(Replicas(client).empty());
	EXPECT_TRUE(client.lookup("Floor").is_alive());
}

TEST(ReplicationRules, AReplicatedEntityFromNeitherAPrefabNorTheLevelIsAnError) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host();
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	server.entity("Loose").set<spatial::Transform>({}).add<Replicated>();
	server.entity("Placed").add<engine::ecs::LevelEntity>().set<spatial::Transform>({}).add<Replicated>();
	worlds.Step(10);
	EXPECT_NE(log.Output().find("'::Loose'"), std::string::npos) << log.Output();
	EXPECT_EQ(log.Output().find("Placed"), std::string::npos);
	EXPECT_EQ(log.Output().find("Loose"), log.Output().rfind("Loose")); // once
	EXPECT_TRUE(Replicas(client).empty());
}

TEST(ReplicationRules, AnUntaggedPrefabIsMissedOnlyWhenItIsSpawned) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host();
	flecs::world& client = worlds.AddWorld();
	client.lookup("Barrel").destruct(); // as a build without it
	networking::Join(client, worlds.Connection());
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	worlds.Step(5);

	Spawn(server, "Barrel", {}).add<Replicated>();
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).failure != networking::NetworkFailure::None; }));
	worlds.Step(3);
	EXPECT_EQ(Status(client).failure, networking::NetworkFailure::BadMessage);
	const std::string why = "there is no prefab 'Barrel' to spawn";
	EXPECT_EQ(Status(client).failureText, why);
	EXPECT_NE(log.Output().find("[error] [Replication] " + why), std::string::npos) << log.Output();
	EXPECT_NE(log.Output().find("A Client's Session ended: " + why), std::string::npos) << log.Output();
}

TEST(ReplicationRules, ABuildMissingAReplicatedPrefabIsRefused) {
	NetworkTestWorlds worlds{[](engine::EngineContext& context) {
		context.GetWorld()->prefab("Door").add<Replicated>();
	}};
	worlds.Host();
	flecs::world& client = worlds.AddWorld();
	client.lookup("Door").destruct(); // as a build without it
	networking::Join(client, worlds.Connection());
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).failure != networking::NetworkFailure::None; }));
	EXPECT_EQ(Status(client).failure, networking::NetworkFailure::Refused);
}

} // namespace
