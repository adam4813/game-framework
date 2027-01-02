// Replicated entities in whole worlds: what a Server spawns, moves and destroys, as Remote Clients show it. It uses the
// public test library, and compares only what the worlds show.

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <gtest/gtest.h>

#include "engine/ecs/opaque_containers.hpp"
#include "engine/level/level.hpp"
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

struct Health {
	int value{0};
	std::string note;
};
struct Stunned {};
// Inherited from a prefab rather than copied.
struct Charge {
	float amount{0.0F};
};
struct Blob {
	std::string text;
};

// Ordered, compared with ==.
struct Door {
	bool open{false};
	bool operator==(const Door&) const = default;
};
// Ordered, without ==, so compared by encoding.
struct Poster {
	std::string text;
};
// Ordered, with delta functions that send the entries added.
struct Ledger {
	std::vector<int> entries;
	std::string title;
	// Not reflected: what has been written. A Ledger newly set has written nothing.
	bool fresh{true};
	std::size_t written{0};
};
// What a Client was given to apply, and whether it refuses it.
struct Applied {
	std::vector<std::size_t> sizes;
	bool refuse{false};
};

networking::DeltaResult WriteEntries(Ledger& ledger, std::vector<std::byte>& out) {
	const std::size_t from = std::exchange(ledger.written, ledger.entries.size());
	if (std::exchange(ledger.fresh, false)) {
		return networking::DeltaResult::Whole;
	}
	if (from == ledger.entries.size()) {
		return networking::DeltaResult::Nothing;
	}
	const auto added = std::as_bytes(std::span{ledger.entries}.subspan(from));
	out.insert(out.end(), added.begin(), added.end());
	return networking::DeltaResult::Change;
}

bool AppendEntries(Ledger& ledger, const std::span<const std::byte> change) {
	if (change.size() % sizeof(int) != 0) {
		return false;
	}
	const std::size_t from = ledger.entries.size();
	ledger.entries.resize(from + change.size() / sizeof(int));
	std::memcpy(ledger.entries.data() + from, change.data(), change.size());
	return true;
}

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

void Components(flecs::world& world) {
	world.component<Health>().member(&Health::value, "value").member(&Health::note, "note");
	world.component<Stunned>();
	world.component<Charge>().member(&Charge::amount, "amount").add(flecs::OnInstantiate, flecs::Inherit);
	world.component<Blob>().member(&Blob::text, "text");
	EXPECT_TRUE(networking::RegisterReplicated<Health>(world));
	EXPECT_TRUE(networking::RegisterReplicated<Stunned>(world));
	EXPECT_TRUE(networking::RegisterReplicated<Charge>(world));
	EXPECT_TRUE(networking::RegisterReplicated<Blob>(world));

	constexpr networking::ReplicationOptions kOrdered{.delivery = networking::Delivery::Ordered};
	engine::ecs::RegisterVector<int>(world);
	world.component<Door>().member(&Door::open, "open");
	world.component<Poster>().member(&Poster::text, "text");
	world.component<Ledger>().member(&Ledger::entries, "entries").member(&Ledger::title, "title");
	world.component<Applied>();
	world.set<Applied>({});
	EXPECT_TRUE(networking::RegisterReplicated<Door>(world, kOrdered));
	EXPECT_TRUE(networking::RegisterReplicated<Poster>(world, kOrdered));
	const flecs::entity_t applied = world.id<Applied>();
	EXPECT_TRUE(
		networking::RegisterReplicated<Ledger>(
			world,
			kOrdered,
			{.write = WriteEntries,
			 .apply = [raw = world.c_ptr(), applied](Ledger& ledger, const std::span<const std::byte> change) {
				 auto* seen = static_cast<Applied*>(ecs_get_mut_id(raw, applied, applied));
				 seen->sizes.push_back(change.size() / sizeof(int));
				 return !seen->refuse && AppendEntries(ledger, change);
			 }}
		)
	);
}

void Prefabs(flecs::world& world) {
	world.prefab("Knight").add<Replicated>().set<spatial::Transform>({}).set<Health>({100, "full"}).set<Charge>({1.0F});
	world.prefab("Crate").set<spatial::Transform>({}).add<Replicated>();
	// Not Replicated itself: its instances are tagged one by one.
	world.prefab("Barrel").set<spatial::Transform>({});
	world.prefab("Statue").set<spatial::Transform>({}).add<Replicated>().add<networking::NoMovementReplication>();
	const flecs::entity wagon = world.prefab("Wagon").set<spatial::Transform>({}).add<Replicated>();
	world.prefab("Hatch").child_of(wagon).set<spatial::Transform>({}).add<Replicated>();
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
	Components(world);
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
		networking::ReportLevelReady(*client, Status(*client).levelNumber);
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
	Deaf(std::shared_ptr<networking::ITransport> inner, std::shared_ptr<bool> deaf, std::shared_ptr<int> heard = {}) :
			inner_(std::move(inner)), deaf_(std::move(deaf)), heard_(std::move(heard)) {}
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
	std::size_t Unacknowledged(const networking::ConnectionId connection) const override {
		return inner_->Unacknowledged(connection);
	}
	std::optional<std::string> RemoteAddress(const networking::ConnectionId connection) const override {
		return inner_->RemoteAddress(connection);
	}
	std::vector<networking::TransportEvent> Poll() override {
		std::vector<networking::TransportEvent> events = inner_->Poll();
		for (const networking::TransportEvent& event : events) {
			const auto* received = std::get_if<networking::Received>(&event);
			if (heard_ && received != nullptr && received->lane == networking::Lane::Unreliable) {
				++*heard_;
			}
		}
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
	std::shared_ptr<int> heard_; // unreliable Messages received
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
	crates.back().set<Health>({7, "seven"});
	worlds.Step(10);
	const flecs::entity copy = client.entity(Replicas(client)[IdOf(crates.back())].entity);
	ASSERT_TRUE(copy.has<Health>());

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
	// Removed while the Client can't hear: the Full Sync must still say so.
	crates.back().remove<Health>();
	worlds.Step(2);
	EXPECT_FALSE(Matches(server, client));
	*deaf = false;
	EXPECT_TRUE(worlds.StepUntil([&] { return Matches(server, client) && !copy.has<Health>(); }, 30));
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

// The Client's copy of a replicated entity of the Server.
flecs::entity Copy(const flecs::world& client, const flecs::entity original) {
	const auto found = Replicas(client)[IdOf(original)];
	return client.entity(found.entity);
}

bool SameHealth(const flecs::entity a, const flecs::entity b) {
	const Health* mine = a.try_get<Health>();
	const Health* theirs = b.try_get<Health>();
	return mine == nullptr ? theirs == nullptr
						   : theirs != nullptr && mine->value == theirs->value && mine->note == theirs->note;
}

TEST_P(Replication, MarkedComponentsAreSetChangedAndRemovedOnTwoClientsThroughLoss) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 20}}};
	flecs::world& server = worlds.Server();
	const flecs::entity crate = Spawn(server, "Crate", {}).set<Health>({5, "five"});
	// Removed before anyone is sent it: a Client's own instance is given one by its prefab.
	const flecs::entity knight = Spawn(server, "Knight", {});
	knight.remove<Health>();
	worlds.Host({.encoding = GetParam()});
	flecs::world& first = worlds.AddRemoteClient();
	flecs::world& second = worlds.AddRemoteClient();
	// What a prefab only lends is this build's own business.
	first.lookup("Knight").set<Charge>({9.0F});
	int sets = 0;
	first.observer<const Health>().event(flecs::OnSet).each([&sets](const Health&) { ++sets; });
	ASSERT_TRUE(JoinAll(worlds, {&first, &second}));

	const auto same = [&](const flecs::world& client) {
		if (Replicas(client).size() != 2U) {
			return false;
		}
		const flecs::entity a = Copy(client, crate);
		const flecs::entity b = Copy(client, knight);
		return SameHealth(crate, a) && SameHealth(knight, b) && crate.has<Stunned>() == a.has<Stunned>();
	};
	const auto settle = [&] { return worlds.StepUntil([&] { return same(first) && same(second); }); };
	ASSERT_TRUE(settle());
	EXPECT_FALSE(Copy(first, knight).has<Health>());
	EXPECT_EQ(Copy(first, knight).get<Charge>().amount, 9.0F);
	EXPECT_EQ(Copy(second, knight).get<Charge>().amount, 1.0F);

	crate.set<Health>({4, "four, with a longer note"}).add<Stunned>();
	knight.set<Charge>({3.0F});
	ASSERT_TRUE(settle());
	ASSERT_TRUE(worlds.StepUntil([&] { return Copy(first, knight).get<Charge>().amount == 3.0F; }));

	// Other changes don't set it again.
	const int before = sets;
	crate.set<spatial::Transform>({.position = {2.0F, 0.0F, 0.0F}});
	crate.set<Health>({4, "four, with a longer note"});
	worlds.Step(60);
	EXPECT_EQ(sets, before);

	crate.remove<Health>().remove<Stunned>();
	knight.remove<Charge>(); // the override goes, and the prefab's shows again
	ASSERT_TRUE(settle());
	EXPECT_TRUE(worlds.StepUntil([&] { return Copy(first, knight).get<Charge>().amount == 9.0F; }));
}

TEST_P(Replication, AComponentTooLargeForAMessageIsLeftOutAndTheRestGoesOn) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	const flecs::entity crate = Spawn(server, "Crate", {}).set<Blob>({std::string(4000, 'x')});
	worlds.Host({.encoding = GetParam()});
	const auto deaf = std::make_shared<bool>(false);
	const auto heard = std::make_shared<int>(0);
	flecs::world& client = worlds.AddWorld();
	networking::Join(client, {std::make_shared<Deaf>(worlds.Connection().transport, deaf, heard)});
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	worlds.Step(10);
	EXPECT_FALSE(Copy(client, crate).has<Blob>());

	crate.set<Health>({3, "three"}).set<spatial::Transform>({.position = {1.0F, 0.0F, 0.0F}});
	worlds.Step(10);
	EXPECT_TRUE(SameHealth(crate, Copy(client, crate)));
	EXPECT_TRUE(Matches(server, client));
	// It confirms: with nothing new to tell it, the Server is quiet.
	const int settled = *heard;
	worlds.Step(60);
	EXPECT_EQ(*heard, settled);
	const std::string out = log.Output();
	const auto error = out.find("Blob on ");
	EXPECT_NE(error, std::string::npos) << out;
	EXPECT_EQ(out.find("doesn't fit"), out.rfind("doesn't fit"));

	crate.set<Blob>({"small"});
	worlds.Step(10);
	ASSERT_TRUE(Copy(client, crate).has<Blob>());
	EXPECT_EQ(Copy(client, crate).get<Blob>().text, "small");
}

// A Level as a game loads it: one root, and its entities under it. The Server's alone has a Spawner.
void LoadHall(const flecs::world& world, const std::string& level, const bool server) {
	world.lookup("Level") ? world.lookup("Level").destruct() : void();
	const std::string thing = level == "Cellar" ? "Barrel" : "Vase";
	const std::string source = R"({"entities": [
		{"name": "Door", "components": {"transform": {"position": [1, 0, 0]}, "replicated": {}}},
		{"name": ")"
							   + thing
							   + R"(", "components": {"transform": {}, "replicated": {"movement": false}}},
		{"components": {"transform": {}, "replicated": {}}})"
							   + (server ? R"(, {"name": "Spawner", "components": {"replicated": {}}})" : "")
							   + "]}";
	engine::level::LoadLevelFromSource(world, source, world.entity("Level"));
}

flecs::entity In(const flecs::world& world, const char* name) {
	return world.lookup((std::string("Level::") + name).c_str());
}

// Whether the Client's `name` is bound to the Server's and shows what it does.
bool Bound(const flecs::world& server, const flecs::world& client, const char* name) {
	const flecs::entity original = In(server, name);
	const flecs::entity copy = In(client, name);
	return original
		   && copy
		   && original.has<NetworkIdentity>()
		   && copy.has<NetworkIdentity>()
		   && IdOf(original) == IdOf(copy)
		   && SameHealth(original, copy);
}

void Ready(const flecs::world& client) { networking::ReportLevelReady(client, Status(client).levelNumber); }

TEST_P(Replication, LevelEntitiesBindByNameThroughLevelChangesAndDestruction) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 20ms, .jitter = 15ms, .lossPercent = 10}}};
	flecs::world& server = worlds.Server();
	const auto serve = [&server](const std::string& level) {
		LoadHall(server, level, true);
		networking::AnnounceLevel(server, level);
	};
	serve("Hall");
	In(server, "Door").set<Health>({10, "shut"});
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(client); }));
	ASSERT_EQ(Status(client).level, "Hall");
	LoadHall(client, "Hall", false);
	Ready(client);
	ASSERT_TRUE(worlds.StepUntil([&] { return Bound(server, client, "Door") && Bound(server, client, "Vase"); }));
	EXPECT_NE(log.Output().find("has a step with no name"), std::string::npos) << log.Output();
	EXPECT_NE(log.Output().find("no 'Level::Spawner' here to bind"), std::string::npos) << log.Output();

	In(server, "Door").set<Health>({8, "ajar"}).set<spatial::Transform>({.position = {2.0F, 0.0F, 0.0F}});
	// Its movement isn't sent.
	In(server, "Vase").set<spatial::Transform>({.position = {5.0F, 0.0F, 0.0F}});
	In(server, "Spawner").destruct();
	ASSERT_TRUE(worlds.StepUntil([&] {
		return Bound(server, client, "Door") && In(client, "Door").get<spatial::Transform>().position.x == 2.0F;
	}));
	EXPECT_EQ(In(client, "Vase").get<spatial::Transform>().position.x, 0.0F);

	// Destroyed during play, for one who has it and for one who loads it later.
	In(server, "Vase").destruct();
	ASSERT_TRUE(worlds.StepUntil([&] { return !In(client, "Vase"); }));
	flecs::world& late = worlds.AddRemoteClient();
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(late); }));
	LoadHall(late, "Hall", false);
	ASSERT_TRUE(In(late, "Vase"));
	Ready(late);
	EXPECT_TRUE(worlds.StepUntil([&] { return !In(late, "Vase") && Bound(server, late, "Door"); }));

	// Another Level: the old one's entities are let go at once, and nothing of the new one touches them.
	const std::uint32_t hall = Status(client).levelNumber;
	serve("Cellar");
	In(server, "Door").set<Health>({1, "cellar"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).level == "Cellar"; }));
	worlds.Step(20);
	EXPECT_FALSE(In(client, "Door").has<NetworkIdentity>());
	EXPECT_EQ(In(client, "Door").get<Health>().value, 8);

	// And back before the Client has loaded it: a report of the first visit counts for nothing.
	serve("Hall");
	In(server, "Door").set<Health>({3, "again"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).level == "Hall"; }));
	networking::ReportLevelReady(client, hall);
	worlds.Step(20);
	EXPECT_FALSE(In(client, "Door").has<NetworkIdentity>());
	LoadHall(client, "Hall", false);
	Ready(client);
	ASSERT_TRUE(worlds.StepUntil([&] { return Bound(server, client, "Door") && Bound(server, client, "Vase"); }));

	// The same Level again.
	const std::uint32_t before = Status(client).levelNumber;
	In(server, "Vase").destruct();
	worlds.Step(20);
	serve("Hall");
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).levelNumber > before; }));
	LoadHall(client, "Hall", false);
	Ready(client);
	EXPECT_TRUE(worlds.StepUntil([&] { return Bound(server, client, "Door") && Bound(server, client, "Vase"); }));
	worlds.Step(20);
	EXPECT_TRUE(In(client, "Vase")); // what the last load lost is forgotten
	EXPECT_EQ(Status(client).failure, networking::NetworkFailure::None);

	// Leaving takes the ids off, and the Level's entities stay for the game to unload.
	networking::Leave(client);
	worlds.Step(5);
	ASSERT_TRUE(In(client, "Door"));
	EXPECT_EQ(Status(client).levelNumber, 0U);
}

TEST_P(Replication, APrefabFromLevelJsonIsSpawnedAndItsChildrenBound) {
	const auto directory = std::filesystem::temp_directory_path() / "gf_replication_prefab_test";
	std::filesystem::create_directories(directory);
	std::ofstream(directory / "cart.json") << R"({
		"components": {"transform": {}, "replicated": {}},
		"children": [{"name": "Lid", "components": {"transform": {"position": [0, 1, 0]}, "replicated": {}}}]
	})";
	NetworkTestWorlds worlds{
		[](engine::EngineContext& context) {
			Game(context);
			EXPECT_TRUE(engine::level::DefinePrefab(*context.GetWorld(), "Cart", "cart.json"));
		},
		NetworkTestSettings{.assetDirectory = directory.string()}
	};
	flecs::world& server = worlds.Server();
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	const flecs::entity cart = Spawn(server, "Cart", {3.0F, 0.0F, 0.0F});
	cart.lookup("Lid").set<Health>({2, "lid"});
	worlds.Step(10);
	ASSERT_EQ(Replicas(client).size(), 2U);
	const flecs::entity copy = Copy(client, cart);
	const flecs::entity lid = copy.lookup("Lid");
	EXPECT_EQ(IdOf(lid), IdOf(cart.lookup("Lid")));
	EXPECT_TRUE(SameHealth(cart.lookup("Lid"), lid));

	flecs::world& late = worlds.AddRemoteClient();
	cart.lookup("Lid").destruct();
	ASSERT_TRUE(JoinAll(worlds, {&late}));
	EXPECT_TRUE(worlds.StepUntil([&] { return Replicas(late).size() == 1U && !Copy(late, cart).lookup("Lid"); }));
	EXPECT_FALSE(copy.lookup("Lid"));
	cart.destruct();
	worlds.Step(10);
	EXPECT_TRUE(Replicas(client).empty());
}

// The longest any entity a Client shows went without moving, in Frames, while every one of them moved every Frame.
TEST_P(Replication, ASendOfSeveralMessagesIsShownAsItArrivesThroughJitterAndLoss) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 5}}};
	flecs::world& server = worlds.Server();
	std::vector<flecs::entity> crates;
	for (int i = 0; i < 200; ++i) {
		crates.push_back(Spawn(server, "Crate", {0.0F, 0.0F, static_cast<float>(i)}));
	}
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	worlds.Step(60);

	struct Seen {
		float x{0.0F};
		int frame{0};
	};
	std::map<NetworkId, Seen> seen;
	int longest = 0;
	for (int frame = 1; frame <= 300; ++frame) {
		for (std::size_t i = 0; i < crates.size(); ++i) {
			crates[i].set<spatial::Transform>({.position = {static_cast<float>(frame), 0.0F, static_cast<float>(i)}});
		}
		worlds.Step();
		for (const auto& [id, shown] : Replicas(client)) {
			Seen& last = seen.try_emplace(id, Seen{shown.position.x, frame}).first->second;
			longest = std::max(longest, frame - last.frame);
			if (shown.position.x != last.x) {
				last = {shown.position.x, frame};
			}
		}
	}
	EXPECT_EQ(seen.size(), crates.size());
	EXPECT_LE(longest, 20);
}

// A Transport end that loses every fifth unreliable Message it is sent, so that no long send arrives whole.
class Lossy final : public networking::ITransport {
public:
	Lossy(std::shared_ptr<networking::ITransport> inner, std::shared_ptr<bool> lossy) :
			inner_(std::move(inner)), lossy_(std::move(lossy)) {}
	std::expected<networking::ConnectionId, std::string> Connect(const std::string_view address) override {
		return inner_->Connect(address);
	}
	void Send(
		const networking::ConnectionId connection,
		const networking::Lane lane,
		const std::span<const std::byte> payload
	) override {
		inner_->Send(connection, lane, payload);
	}
	void Disconnect(const networking::ConnectionId connection, const std::string_view reason) override {
		inner_->Disconnect(connection, reason);
	}
	std::size_t LargestMessage(const networking::ConnectionId connection, const networking::Lane lane) const override {
		return inner_->LargestMessage(connection, lane);
	}
	std::size_t Unacknowledged(const networking::ConnectionId connection) const override {
		return inner_->Unacknowledged(connection);
	}
	std::optional<std::string> RemoteAddress(const networking::ConnectionId connection) const override {
		return inner_->RemoteAddress(connection);
	}
	std::vector<networking::TransportEvent> Poll() override {
		std::vector<networking::TransportEvent> events = inner_->Poll();
		std::erase_if(events, [this](const networking::TransportEvent& event) {
			const auto* received = std::get_if<networking::Received>(&event);
			return *lossy_
				   && received != nullptr
				   && received->lane == networking::Lane::Unreliable
				   && ++count_ % 5 == 0;
		});
		return events;
	}

private:
	std::shared_ptr<networking::ITransport> inner_;
	std::shared_ptr<bool> lossy_;
	int count_{0};
};

TEST_P(Replication, AValueThatReturnsWhileNoSendArrivesWholeIsShownAsItReturned) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	std::vector<flecs::entity> crates;
	for (int i = 0; i < 300; ++i) {
		crates.push_back(Spawn(server, "Crate", {0.0F, 0.0F, static_cast<float>(i)}));
	}
	const flecs::entity one = crates.front().set<Health>({1, "one"});
	worlds.Host({.encoding = GetParam()});
	const auto lossy = std::make_shared<bool>(false);
	flecs::world& client = worlds.AddWorld();
	networking::Join(client, {std::make_shared<Lossy>(worlds.Connection().transport, lossy)});
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	worlds.Step(10);
	const flecs::entity copy = Copy(client, one);
	ASSERT_TRUE(SameHealth(one, copy));

	*lossy = true;
	int frame = 0;
	// All but the one keep moving, so every send stays several Messages long.
	const auto step = [&] {
		++frame;
		for (std::size_t i = 1; i < crates.size(); ++i) {
			crates[i].set<spatial::Transform>(
				{.position = {0.0F, static_cast<float>(frame % 7), static_cast<float>(i)}}
			);
		}
		worlds.Step();
	};
	const auto shows = [&] {
		return SameHealth(one, copy)
			   && copy.get<spatial::Transform>().position == one.get<spatial::Transform>().position;
	};
	const auto within = [&](const int frames) {
		for (int i = 0; i < frames && !shows(); ++i) {
			step();
		}
		return shows();
	};
	one.set<Health>({2, "two"}).set<spatial::Transform>({.position = {5.0F, 0.0F, 0.0F}});
	ASSERT_TRUE(within(30));
	one.set<Health>({1, "one"}).set<spatial::Transform>({.position = {0.0F, 0.0F, 0.0F}});
	EXPECT_TRUE(within(30));
}

// Whether the Client's Door is bound to the Server's and shows what it does.
bool SameDoor(const flecs::world& server, const flecs::world& client) {
	return Bound(server, client, "Door")
		   && In(server, "Door").has<Stunned>() == In(client, "Door").has<Stunned>()
		   && glm::distance(
				  In(server, "Door").get<spatial::Transform>().position,
				  In(client, "Door").get<spatial::Transform>().position
			  ) < 0.001F;
}

TEST_P(Replication, ALevelEntityDisabledOrUntaggedAndRestoredIsShownAsItIsThen) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 60ms}}};
	flecs::world& server = worlds.Server();
	LoadHall(server, "Hall", true);
	networking::AnnounceLevel(server, "Hall");
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(client); }));
	LoadHall(client, "Hall", false);
	Ready(client);
	const flecs::entity door = In(server, "Door");
	ASSERT_TRUE(worlds.StepUntil([&] { return SameDoor(server, client); }));

	float x = 0.0F;
	for (const bool untag : {false, true}) {
		for (const int away : {1, 2, 30}) {
			SCOPED_TRACE((untag ? "untagged for " : "disabled for ") + std::to_string(away));
			door.add<Stunned>().set<Health>({away, "before"});
			worlds.Step(30);
			for (int frame = 0; frame < 30; ++frame) {
				door.set<spatial::Transform>({.position = {x += 1.0F, 0.0F, 0.0F}});
				worlds.Step();
			}
			untag ? door.remove<Replicated>() : door.disable();
			worlds.Step(away);
			door.remove<Stunned>().set<Health>({away, "after"});
			untag ? door.add<Replicated>() : door.enable();
			worlds.Step(60);
			EXPECT_TRUE(SameDoor(server, client));
		}
	}
}

TEST_P(Replication, APrefabInstanceDisabledOrUntaggedAndRestoredKeepsItsChildren) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	const flecs::entity wagon = Spawn(server, "Wagon", {1.0F, 0.0F, 0.0F});
	const flecs::entity hatch = wagon.lookup("Hatch");
	hatch.set<Health>({1, "hatch"});
	worlds.Step(10);
	ASSERT_EQ(Replicas(client).size(), 2U);

	int value = 1;
	for (const bool untag : {false, true}) {
		SCOPED_TRACE(untag ? "untagged" : "disabled");
		untag ? wagon.remove<Replicated>() : wagon.disable();
		worlds.Step(20);
		EXPECT_TRUE(Replicas(client).empty());
		untag ? wagon.add<Replicated>() : wagon.enable();
		hatch.set<Health>({++value, "again"});
		worlds.Step(20);
		ASSERT_EQ(Replicas(client).size(), 2U);
		const flecs::entity copy = Copy(client, hatch);
		EXPECT_EQ(copy, Copy(client, wagon).lookup("Hatch"));
		EXPECT_TRUE(SameHealth(hatch, copy));
	}
	EXPECT_EQ(log.Output().find("[error]"), std::string::npos) << log.Output();

	// One destroyed before stays destroyed on the new instance.
	hatch.destruct();
	worlds.Step(10);
	wagon.disable();
	worlds.Step(10);
	wagon.enable();
	worlds.Step(20);
	ASSERT_EQ(Replicas(client).size(), 1U);
	EXPECT_FALSE(Copy(client, wagon).lookup("Hatch"));
}

flecs::entity Remake(const flecs::world& server, const int health) {
	return server.entity()
		.child_of(server.lookup("Level"))
		.set_name("Door")
		.add<engine::ecs::LevelEntity>()
		.set<spatial::Transform>({})
		.set<Health>({health, "new"})
		.add<Replicated>();
}

TEST_P(Replication, ALevelEntityMadeAgainUnderItsNameIsBoundAgain) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	LoadHall(server, "Hall", true);
	networking::AnnounceLevel(server, "Hall");
	worlds.Host({.encoding = GetParam()});
	const auto join = [&]() -> flecs::world& {
		flecs::world& client = worlds.AddRemoteClient();
		EXPECT_TRUE(worlds.StepUntil([&] { return Joined(client); }));
		LoadHall(client, "Hall", false);
		Ready(client);
		return client;
	};
	flecs::world& client = join();
	ASSERT_TRUE(worlds.StepUntil([&] { return Bound(server, client, "Door"); }));

	// Within one Frame.
	const NetworkId first = IdOf(In(server, "Door"));
	In(server, "Door").destruct();
	Remake(server, 2);
	worlds.Step(10);
	EXPECT_NE(IdOf(In(server, "Door")), first);
	EXPECT_TRUE(SameDoor(server, client));
	flecs::world& late = join();
	EXPECT_TRUE(worlds.StepUntil([&] { return SameDoor(server, late); }));

	// Some Frames later, a Client that had it has destroyed its own and has no way to make another.
	In(server, "Door").destruct();
	worlds.Step(10);
	EXPECT_FALSE(In(client, "Door"));
	const flecs::entity door = Remake(server, 3);
	worlds.Step(10);
	door.disable();
	worlds.Step(10);
	door.enable();
	worlds.Step(10);
	EXPECT_FALSE(In(client, "Door"));
	flecs::world& later = join();
	EXPECT_TRUE(worlds.StepUntil([&] { return SameDoor(server, later); }));

	const std::string out = log.Output();
	const std::string warning = "no 'Level::Door' here to bind";
	const auto count = [&out, &warning] {
		std::size_t found = 0;
		for (auto at = out.find(warning); at != std::string::npos; at = out.find(warning, at + 1)) {
			++found;
		}
		return found;
	};
	EXPECT_EQ(count(), 2U) << out; // once on each Client that had destroyed its own
}

// ── Ordered components ──

const NetworkTestSettings kBadNetwork{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 20}};

// Every value of T a Client's entities are set to, in turn; "gone" for a removal.
template<typename T>
std::shared_ptr<std::vector<std::string>> Record(flecs::world& client, std::string (*describe)(const T&)) {
	auto seen = std::make_shared<std::vector<std::string>>();
	client.observer<const T>().event(flecs::OnSet).each([seen, describe](const T& value) {
		seen->push_back(describe(value));
	});
	client.observer<const T>().event(flecs::OnRemove).each([seen](const T&) { seen->emplace_back("gone"); });
	return seen;
}

std::string DoorText(const Door& door) { return door.open ? "open" : "shut"; }
std::string PosterText(const Poster& poster) { return poster.text; }
std::string LedgerText(const Ledger& ledger) {
	std::string text = ledger.title;
	for (const int entry : ledger.entries) {
		text += ' ' + std::to_string(entry);
	}
	return text;
}

std::vector<int> Entries(const flecs::world& client, const flecs::entity original) {
	if (Replicas(client).count(IdOf(original)) == 0) {
		return {};
	}
	const Ledger* ledger = Copy(client, original).try_get<Ledger>();
	return ledger == nullptr ? std::vector<int>{} : ledger->entries;
}

void Append(const flecs::entity entity, const int entry) { entity.get_mut<Ledger>().entries.push_back(entry); }

TEST_P(Replication, EveryChangeOfAnOrderedComponentArrivesInOrderThroughLoss) {
	NetworkTestWorlds worlds{Game, kBadNetwork};
	flecs::world& server = worlds.Server();
	const flecs::entity crate = Spawn(server, "Crate", {}).set<Door>({false}).set<Health>({1, "one"});
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	const auto seen = Record<Door>(client, DoorText);
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	ASSERT_TRUE(worlds.StepUntil([&] { return !seen->empty(); }));

	// A Tick apart, so between two sends of Latest state.
	for (int i = 0; i < 3; ++i) {
		crate.set<Door>({true});
		worlds.Step();
		crate.set<Door>({false});
		worlds.Step();
	}
	// Writes within one Tick are one change, and one that ends where it began is none.
	crate.set<Door>({true}).set<Door>({false});
	worlds.Step();
	crate.remove<Door>();
	worlds.Step();
	crate.set<Door>({true});
	worlds.Step(2);
	crate.set<Health>({2, "two"});

	const std::vector<std::string> expected{"shut", "open", "shut", "open", "shut", "open", "shut", "gone", "open"};
	ASSERT_TRUE(worlds.StepUntil([&] { return seen->size() >= expected.size(); }));
	EXPECT_TRUE(worlds.StepUntil([&] { return SameHealth(crate, Copy(client, crate)); }));
	worlds.Step(60);
	EXPECT_EQ(*seen, expected);
}

TEST_P(Replication, ADeltaTypeSendsWhatChangedAndALateJoinerGetsAllOfItWithoutGapOrRepeat) {
	NetworkTestWorlds worlds{Game, kBadNetwork};
	flecs::world& server = worlds.Server();
	const flecs::entity crate = Spawn(server, "Crate", {}).set<Ledger>({.entries = {0}, .title = "log"});
	worlds.Host({.encoding = GetParam()});
	flecs::world& early = worlds.AddRemoteClient();
	const auto earlySeen = Record<Ledger>(early, LedgerText);
	ASSERT_TRUE(JoinAll(worlds, {&early}));
	ASSERT_TRUE(worlds.StepUntil([&] { return Entries(early, crate).size() == 1; }));

	// Changing every Tick while another joins.
	int next = 1;
	for (; next < 10; ++next) {
		Append(crate, next);
		worlds.Step();
	}
	flecs::world& late = worlds.AddRemoteClient();
	const auto lateSeen = Record<Ledger>(late, LedgerText);
	bool ready = false;
	for (; next < 90; ++next) {
		Append(crate, next);
		worlds.Step();
		if (!ready && Joined(late)) {
			Ready(late);
			ready = true;
		}
	}
	const std::vector<int> all = crate.get<Ledger>().entries;
	ASSERT_TRUE(worlds.StepUntil([&] { return Entries(early, crate) == all && Entries(late, crate) == all; }));

	// Only what was added crossed: the early Client was set once, and given one entry at a time since.
	EXPECT_EQ(early.get<Applied>().sizes, std::vector<std::size_t>(all.size() - 1, 1));
	EXPECT_EQ(earlySeen->size(), all.size());
	// The late one was given the whole as it stood, then exactly what followed.
	ASSERT_FALSE(late.get<Applied>().sizes.empty());
	EXPECT_LT(late.get<Applied>().sizes.size(), all.size() - 10);
	EXPECT_EQ(lateSeen->size(), late.get<Applied>().sizes.size() + 1);
	EXPECT_EQ(late.get<Applied>().sizes, std::vector<std::size_t>(lateSeen->size() - 1, 1));

	// Nothing said to have changed, nothing is looked at: the title differs and isn't sent.
	crate.get_mut<Ledger>().title = "unsaid";
	worlds.Step(60);
	EXPECT_EQ(Copy(early, crate).get<Ledger>().title, "log");
	// One newly set says it is all new.
	crate.set<Ledger>({.entries = {7}, .title = "anew"});
	EXPECT_TRUE(worlds.StepUntil([&] { return Copy(early, crate).get<Ledger>().title == "anew"; }));
	EXPECT_EQ(Entries(early, crate), std::vector<int>{7});
}

TEST_P(Replication, AChangeTheApplyFunctionRefusesEndsTheSession) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	const flecs::entity crate = Spawn(server, "Crate", {}).set<Ledger>({.entries = {1}});
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	ASSERT_TRUE(worlds.StepUntil([&] { return Entries(client, crate).size() == 1; }));
	client.get_mut<Applied>().refuse = true;
	Append(crate, 2);
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).failure == networking::NetworkFailure::BadMessage; }));
	EXPECT_NE(Status(client).failureText.find("Ledger"), std::string::npos) << Status(client).failureText;
}

// A whole value that can't go leaves the Client behind, so no change may follow until one has.
TEST_P(Replication, NoChangeFollowsAWholeValueThatCouldNotBeSent) {
	const test_support::ScopedDefaultLogger log;
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	const flecs::entity crate = Spawn(server, "Crate", {}).set<Ledger>({.entries = {1}, .title = "log"});
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	ASSERT_TRUE(worlds.StepUntil([&] { return Entries(client, crate).size() == 1; }));

	int next = 100;
	// Text with a NUL can't be encoded, and 17 MB is more than a Client accepts.
	for (const std::string& unsendable : {std::string("a\0b", 3), std::string(17 * 1024 * 1024, 'x')}) {
		const std::vector<int> before = Entries(client, crate);
		crate.set<Ledger>({.entries = {next}, .title = unsendable});
		worlds.Step(3);
		Append(crate, next + 1);
		worlds.Step(3);
		EXPECT_EQ(Entries(client, crate), before);

		// Put right without a word to the delta function.
		crate.get_mut<Ledger>().title = "fine";
		EXPECT_TRUE(worlds.StepUntil([&] { return Entries(client, crate) == crate.get<Ledger>().entries; }));
		Append(crate, next + 2);
		EXPECT_TRUE(worlds.StepUntil([&] { return Entries(client, crate) == crate.get<Ledger>().entries; }));
		next += 100;
	}
}

// An end that hands over at most a few of what arrives each time, in order, as a slow link does.
class Trickle final : public networking::ITransport {
public:
	explicit Trickle(std::unique_ptr<networking::ITransport> inner) : inner_(std::move(inner)) {}
	std::expected<networking::ConnectionId, std::string> Connect(const std::string_view address) override {
		return inner_->Connect(address);
	}
	void Send(
		const networking::ConnectionId connection,
		const networking::Lane lane,
		const std::span<const std::byte> payload
	) override {
		inner_->Send(connection, lane, payload);
	}
	void Disconnect(const networking::ConnectionId connection, const std::string_view reason) override {
		inner_->Disconnect(connection, reason);
	}
	std::size_t LargestMessage(const networking::ConnectionId connection, const networking::Lane lane) const override {
		return inner_->LargestMessage(connection, lane);
	}
	std::size_t Unacknowledged(const networking::ConnectionId connection) const override {
		return inner_->Unacknowledged(connection);
	}
	std::optional<std::string> RemoteAddress(const networking::ConnectionId connection) const override {
		return inner_->RemoteAddress(connection);
	}
	std::vector<networking::TransportEvent> Poll() override {
		for (networking::TransportEvent& event : inner_->Poll()) {
			waiting_.push_back(std::move(event));
		}
		std::vector<networking::TransportEvent> events;
		while (!waiting_.empty() && events.size() < 4) {
			events.push_back(std::move(waiting_.front()));
			waiting_.pop_front();
		}
		return events;
	}

private:
	std::unique_ptr<networking::ITransport> inner_;
	std::deque<networking::TransportEvent> waiting_;
};

TEST_P(Replication, AComponentLargerThanAMessageArrivesWholeAlsoAcrossALevelChange) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	// One that carries little in each Message.
	const auto narrow =
		std::make_shared<networking::InMemoryTransport>(networking::InMemorySettings{.largestReliableMessage = 512});
	const auto serve = [&server](const std::string& level) {
		LoadHall(server, level, true);
		networking::AnnounceLevel(server, level);
	};
	serve("Hall");
	const std::string first(20000, 'a');
	const std::string second(20000, 'b');
	const std::string third(20000, 'c');
	const flecs::entity crate = Spawn(server, "Crate", {}).set<Poster>({first});
	In(server, "Door").set<Poster>({first});
	worlds.Host({.transports = {narrow}, .encoding = GetParam()});
	flecs::world& client = worlds.AddWorld();
	const auto seen = Record<Poster>(client, PosterText);
	networking::Join(client, {std::make_shared<Trickle>(narrow->MakeConnectingEnd())});
	ASSERT_TRUE(worlds.StepUntil([&] { return Joined(client); }));
	LoadHall(client, "Hall", false);
	Ready(client);
	const auto shows = [&](const flecs::entity copy, const std::string& text) {
		return copy && copy.has<Poster>() && copy.get<Poster>().text == text;
	};
	const auto both = [&](const std::string& text) {
		return Replicas(client).count(IdOf(crate)) != 0
			   && shows(Copy(client, crate), text)
			   && shows(In(client, "Door"), text);
	};
	ASSERT_TRUE(worlds.StepUntil([&] { return both(first); }));

	// The Level changes while the Client is part way through the pieces.
	crate.set<Poster>({second});
	In(server, "Door").set<Poster>({second});
	worlds.Step(5);
	ASSERT_EQ(Copy(client, crate).get<Poster>().text, first);
	serve("Cellar");
	In(server, "Door").set<Poster>({third});
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).level == "Cellar"; }));
	LoadHall(client, "Cellar", false);
	Ready(client);
	EXPECT_TRUE(worlds.StepUntil([&] {
		return shows(Copy(client, crate), second) && shows(In(client, "Door"), third);
	}));
	EXPECT_TRUE(Joined(client));
	// Nothing part received was ever shown.
	EXPECT_TRUE(std::ranges::all_of(*seen, [&](const std::string& text) {
		return text == first || text == second || text == third || text == "gone";
	}));

	// Destroyed while a change to it is on the way.
	crate.set<Poster>({third});
	worlds.Step(5);
	const NetworkId gone = IdOf(crate);
	crate.destruct();
	EXPECT_TRUE(worlds.StepUntil([&] { return Replicas(client).count(gone) == 0; }));
	EXPECT_TRUE(Joined(client));
}

TEST_P(Replication, LatestAndOrderedOfOneEntityEndInTheServersStateAfterAFullSync) {
	NetworkTestWorlds worlds{Game, kBadNetwork};
	flecs::world& server = worlds.Server();
	const flecs::entity crate = Spawn(server, "Crate", {})
									.set<Health>({1, "one"})
									.set<Door>({true})
									.set<Poster>({std::string(1'000'000, 'p')})
									.add<Stunned>();
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	const auto same = [&] {
		if (Replicas(client).count(IdOf(crate)) == 0) {
			return false;
		}
		const flecs::entity copy = Copy(client, crate);
		return SameHealth(crate, copy)
			   && copy.has<Door>() == crate.has<Door>()
			   && copy.has<Poster>()
			   && copy.get<Poster>().text == crate.get<Poster>().text;
	};
	EXPECT_TRUE(worlds.StepUntil(same));
	// A Level change makes Latest state start again.
	networking::AnnounceLevel(server, "Again");
	crate.set<Health>({2, "two"}).remove<Door>();
	crate.set<Poster>({"short"});
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).level == "Again"; }));
	Ready(client);
	EXPECT_TRUE(worlds.StepUntil(same));
}

TEST(ReplicationRules, ABuildWhoseComponentHasAnotherFieldIsRefused) {
	struct Lamp {
		bool lit{false};
	};
	const char* field = "lit";
	NetworkTestWorlds worlds{[&field](engine::EngineContext& context) {
		flecs::world& world = *context.GetWorld();
		world.component<Lamp>("Lamp").member<bool>(field);
		EXPECT_TRUE(networking::RegisterReplicated<Lamp>(world));
		EXPECT_FALSE(networking::RegisterReplicated<Lamp>(world));
	}};
	worlds.Host();
	field = "on"; // the build joining has renamed it
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(worlds.StepUntil([&] { return Status(client).failure != networking::NetworkFailure::None; }));
	EXPECT_EQ(Status(client).failure, networking::NetworkFailure::Refused);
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
	EXPECT_EQ(log.Output().find("'::Placed'"), std::string::npos);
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
