// Links between replicated entities in whole worlds: parents, and components that name other entities, as Remote Clients
// show them. It uses the public test library, and compares only what the worlds show.

#include <algorithm>
#include <cmath>
#include <deque>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <gtest/gtest.h>

#include "engine/ecs/opaque_containers.hpp"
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
using networking::Replicated;

namespace {

using namespace std::chrono_literals;

struct Aim {
	flecs::entity target;
	// To reflection this is a number, whatever the game means by it.
	flecs::entity_t number{0};
};
struct Seat {
	flecs::entity rider;
	bool operator==(const Seat&) const = default;
};
// Ordered: entity fields through a list and a nested struct.
struct Crew {
	std::vector<flecs::entity> members;
	std::vector<Seat> seats;
	Seat captain;
	bool operator==(const Crew&) const = default;
};

// What a Client's observers saw being set.
struct Seen {
	int aims{0};
	int crews{0};
};

void Game(engine::EngineContext& context) {
	flecs::world& world = *context.GetWorld();
	context.GetModuleRegistry().Import(world, "physics");
	world.component<Aim>().member(&Aim::target, "target").member(&Aim::number, "number");
	world.component<Seat>().member(&Seat::rider, "rider");
	engine::ecs::RegisterVector<flecs::entity>(world);
	engine::ecs::RegisterVector<Seat>(world);
	world.component<Crew>()
		.member(&Crew::members, "members")
		.member(&Crew::seats, "seats")
		.member(&Crew::captain, "captain");
	world.component<Seen>();
	world.set<Seen>({});
	EXPECT_TRUE(networking::RegisterReplicated<Aim>(world));
	EXPECT_TRUE(networking::RegisterReplicated<Crew>(world, {.delivery = networking::Delivery::Ordered}));
	world.observer<const Aim>().event(flecs::OnSet).each([](const flecs::entity e, const Aim&) {
		e.world().get_mut<Seen>().aims++;
	});
	world.observer<const Crew>().event(flecs::OnSet).each([](const flecs::entity e, const Crew&) {
		e.world().get_mut<Seen>().crews++;
	});

	world.prefab("Crate").set<spatial::Transform>({}).add<Replicated>();
	// A body the game moves itself, as a carried prop is.
	world.prefab("Lamp")
		.add<Replicated>()
		.set<spatial::Transform>({})
		.set<physics::CollisionShape>({.type = physics::ShapeType::Sphere, .sphere_radius = 0.2F})
		.set<physics::RigidBody>({.motion_type = physics::MotionType::Kinematic});
	const flecs::entity wagon = world.prefab("Wagon").set<spatial::Transform>({}).add<Replicated>();
	world.prefab("Hatch").child_of(wagon).set<spatial::Transform>({.position = {0.0F, 1.0F, 0.0F}}).add<Replicated>();
}

// The Level each world loads for itself.
void Level(flecs::world& world) {
	const flecs::entity shelf =
		world.entity("Shelf").add<engine::ecs::LevelEntity>().add<Replicated>().set<spatial::Transform>(
			{.position = {0.0F, 2.0F, 0.0F}}
		);
	const flecs::entity box =
		world.entity("Box").child_of(shelf).add<engine::ecs::LevelEntity>().add<Replicated>().set<spatial::Transform>(
			{.position = {1.0F, 0.0F, 0.0F}}
		);
	world.entity("Coin").child_of(box).add<engine::ecs::LevelEntity>().add<Replicated>().set<spatial::Transform>(
		{.position = {0.0F, 0.5F, 0.0F}}
	);
}

flecs::entity Spawn(const flecs::world& world, const char* prefab, const glm::vec3& position) {
	return world.entity()
		.is_a(world.lookup(prefab))
		.set<spatial::Transform>({.position = position, .scale = glm::vec3{1.0F}});
}

// The entity a Client has for the Server's, or a null one.
flecs::entity On(const flecs::world& client, const flecs::entity theirs) {
	flecs::entity found;
	if (const auto* identity = theirs.try_get<NetworkIdentity>()) {
		client.each([&](const flecs::entity e, const NetworkIdentity& ours) {
			if (ours.id == identity->id) {
				found = e;
			}
		});
	}
	return found;
}

glm::vec3 At(const flecs::entity entity) { return entity.get<spatial::WorldTransform>().position; }

glm::quat Turned(const flecs::entity entity) { return entity.get<spatial::WorldTransform>().orientation; }

// The Client has `theirs` under the parent the Server has it under, and where the Server has it.
bool Same(const flecs::world& client, const flecs::entity theirs) {
	const flecs::entity ours = On(client, theirs);
	if (!ours || !ours.has<spatial::WorldTransform>()) {
		return false;
	}
	const flecs::entity parent = theirs.parent();
	const flecs::entity expected = parent ? On(client, parent) : flecs::entity{};
	return static_cast<bool>(parent) == static_cast<bool>(expected)
		   && ours.parent() == expected
		   && glm::distance(At(ours), At(theirs)) < 0.01F
		   && std::abs(glm::dot(Turned(ours), Turned(theirs))) > 0.999F;
}

bool JoinAll(NetworkTestWorlds& worlds, const std::vector<flecs::world*>& clients) {
	const auto joined = [](const flecs::world* client) {
		return client->get<networking::NetworkStatus>().progress == networking::JoinProgress::Joined;
	};
	if (!worlds.StepUntil([&] { return std::ranges::all_of(clients, joined); })) {
		return false;
	}
	for (const flecs::world* client : clients) {
		networking::ReportLevelReady(*client, client->get<networking::NetworkStatus>().levelNumber);
	}
	return true;
}

class ReplicatedLinks : public testing::TestWithParam<MessageEncoding> {};

INSTANTIATE_TEST_SUITE_P(
	Encodings,
	ReplicatedLinks,
	testing::Values(MessageEncoding::Binary, MessageEncoding::Json),
	[](const auto& info) { return info.param == MessageEncoding::Binary ? "Binary" : "Json"; }
);

// The stated limit: a Client's prop is never further than this from somewhere the Server had it in the last second. A
// step of the carrier is five times that, and a parent applied without its position, or the reverse, metres.
TEST_P(ReplicatedLinks, PickingUpAndDroppingWhileBothMoveShowsNoJump) {
	constexpr float kLimit = 0.01F;
	constexpr std::size_t kWindow = 60;
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 20}}};
	flecs::world& server = worlds.Server();
	const flecs::entity carrier = Spawn(server, "Crate", {10.0F, 0.0F, 0.0F});
	const std::vector<flecs::entity> props{
		Spawn(server, "Crate", {10.0F, 1.0F, 0.5F}),
		Spawn(server, "Lamp", {10.0F, 1.0F, -0.5F}),
	};
	const std::vector<glm::vec3> hands{{0.0F, 1.0F, 0.5F}, {0.0F, 1.0F, -0.5F}};
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	ASSERT_TRUE(worlds.StepUntil([&] { return Same(client, props[0]) && Same(client, props[1]); }));
	// This is about what is received and how it is applied; interpolation_test.cpp covers what is shown of it.
	for (const flecs::entity theirs : {carrier, props[0], props[1]}) {
		On(client, theirs).add<networking::NoInterpolation>();
	}

	std::vector<std::deque<glm::vec3>> path(props.size());
	int carried = 0;
	int shownCarried = 0;
	for (int frame = 0; frame < 600; ++frame) {
		const float t = static_cast<float>(frame) / 60.0F;
		const glm::vec3 at{10.0F + 3.0F * t, 0.0F, std::sin(t)};
		carrier.set<spatial::Transform>({.position = at, .rotation = {0.0F, 0.5F * t, 0.0F}});
		const bool holding = (frame / 45) % 2 == 1;
		for (std::size_t i = 0; i < props.size(); ++i) {
			const flecs::entity prop = props[i];
			if (holding && prop.parent() != carrier) {
				prop.child_of(carrier);
				prop.set<spatial::Transform>({.position = hands[i], .scale = glm::vec3{1.0F}});
				++carried;
			}
			else if (!holding && prop.parent() == carrier) {
				const glm::vec3 left = At(prop);
				prop.remove(flecs::ChildOf, flecs::Wildcard);
				prop.set<spatial::Transform>({.position = left, .scale = glm::vec3{1.0F}});
			}
			else if (!holding) {
				// Rolling along beside the carrier.
				prop.set<spatial::Transform>(
					{.position = at + glm::vec3{0.0F, 1.0F, hands[i].z}, .scale = glm::vec3{1.0F}}
				);
			}
		}
		worlds.Step();
		for (std::size_t i = 0; i < props.size(); ++i) {
			path[i].push_back(At(props[i]));
			if (path[i].size() > kWindow) {
				path[i].pop_front();
			}
			const flecs::entity ours = On(client, props[i]);
			ASSERT_TRUE(ours);
			const glm::vec3 shown = At(ours);
			float nearest = 1000.0F;
			for (const glm::vec3& was : path[i]) {
				nearest = std::min(nearest, glm::distance(shown, was));
			}
			ASSERT_LT(nearest, kLimit) << "frame " << frame << " prop " << i << " at " << shown.x;
			if (ours.parent() == On(client, carrier)) {
				++shownCarried;
				// Movement is relative to the parent.
				ASSERT_LT(glm::distance(ours.get<spatial::Transform>().position, hands[i]), 0.001F);
			}
		}
	}
	EXPECT_GT(carried, 5);
	EXPECT_GT(shownCarried, 100);
	EXPECT_TRUE(worlds.StepUntil([&] { return Same(client, props[0]) && Same(client, props[1]); }));
}

// The Destroy is reliable and the new parent isn't: under heavy loss it arrives first nearly every time.
TEST_P(ReplicatedLinks, DestroyingAParentJustLeftTakesOnlyWhatTheServerDestroys) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 60}}};
	flecs::world& server = worlds.Server();
	const flecs::entity prop = Spawn(server, "Crate", {1.0F, 1.0F, 0.0F});
	const flecs::entity lamp = Spawn(server, "Lamp", {2.0F, 1.0F, 0.0F});
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));

	for (int round = 0; round < 12; ++round) {
		const flecs::entity carrier = Spawn(server, "Crate", {5.0F + static_cast<float>(round), 0.0F, 0.0F});
		for (const flecs::entity held : {prop, lamp}) {
			held.child_of(carrier);
			held.set<spatial::Transform>({.position = {0.0F, 1.0F, 0.0F}, .scale = glm::vec3{1.0F}});
		}
		const flecs::entity stays = Spawn(server, "Crate", {0.0F, 2.0F, 0.0F}).child_of(carrier);
		ASSERT_TRUE(worlds.StepUntil([&] { return Same(client, prop) && Same(client, lamp) && Same(client, stays); }))
			<< "round "
			<< round;
		const flecs::entity ours = On(client, prop);
		const flecs::entity ourLamp = On(client, lamp);
		const flecs::entity ourStays = On(client, stays);

		// Onto the ground, or into hands made this very Frame, and the old ones destroyed with the rest of what they hold.
		const flecs::entity next = round % 3 == 2 ? Spawn(server, "Crate", {-3.0F, 0.0F, 0.0F}) : flecs::entity{};
		for (const flecs::entity held : {prop, lamp}) {
			if (next) {
				held.child_of(next);
			}
			else {
				held.remove(flecs::ChildOf, flecs::Wildcard);
			}
			held.set<spatial::Transform>({.position = {3.0F, 0.0F, 1.0F}, .scale = glm::vec3{1.0F}});
		}
		if (round % 3 == 1) {
			worlds.Step();
		}
		carrier.destruct();
		// A lost reliable Message is sent again, so the Destroys may take a while.
		for (int frame = 0; ourStays.is_alive(); ++frame) {
			worlds.Step();
			ASSERT_TRUE(ours.is_alive() && ourLamp.is_alive()) << "round " << round;
			ASSERT_LT(frame, 600) << "round " << round;
		}
		ASSERT_TRUE(worlds.StepUntil([&] { return Same(client, prop) && Same(client, lamp); })) << "round " << round;
	}
}

TEST_P(ReplicatedLinks, ALateJoinerGetsWhatHasBeenMovedAboutAndLeavingPutsTheLevelBack) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 20}}};
	flecs::world& server = worlds.Server();
	Level(server);
	networking::AnnounceLevel(server, "Hall");
	worlds.Host({.encoding = GetParam()});
	flecs::world& early = worlds.AddRemoteClient();
	Level(early);
	ASSERT_TRUE(JoinAll(worlds, {&early}));
	worlds.Step(30);

	const flecs::entity shelf = server.lookup("Shelf");
	const flecs::entity box = server.lookup("Shelf::Box");
	const flecs::entity coin = server.lookup("Shelf::Box::Coin");
	// A Level entity into the hands of something spawned later; a prefab's child out of its root, which goes; and a
	// child that stays under its own.
	const flecs::entity carrier = Spawn(server, "Crate", {6.0F, 0.0F, 0.0F});
	box.child_of(carrier);
	box.set<spatial::Transform>({.position = {0.0F, 1.0F, 0.0F}});
	const flecs::entity wagon = Spawn(server, "Wagon", {-6.0F, 0.0F, 0.0F});
	const flecs::entity hatch = wagon.lookup("Hatch");
	const flecs::entity kept = Spawn(server, "Wagon", {-9.0F, 0.0F, 0.0F});
	worlds.Step(60);
	EXPECT_TRUE(Same(early, box) && Same(early, coin) && Same(early, hatch));
	EXPECT_EQ(On(early, hatch).parent(), On(early, wagon));

	hatch.child_of(shelf);
	hatch.set<spatial::Transform>({.position = {0.0F, 3.0F, 0.0F}});
	wagon.destruct();
	ASSERT_TRUE(worlds.StepUntil([&] { return Same(early, hatch); }));

	flecs::world& late = worlds.AddRemoteClient();
	Level(late);
	ASSERT_TRUE(JoinAll(worlds, {&late}));
	ASSERT_TRUE(worlds.StepUntil([&] {
		return Same(late, box) && Same(late, coin) && Same(late, hatch) && Same(late, kept.lookup("Hatch"));
	}));
	EXPECT_EQ(On(late, coin).parent(), On(late, box));

	// The shelf goes, and with it on every Client what the Server destroys: not the box, which is elsewhere.
	const flecs::entity lateBox = On(late, box);
	const flecs::entity earlyHatch = On(early, hatch);
	shelf.destruct();
	worlds.Step(60);
	EXPECT_TRUE(lateBox.is_alive() && Same(early, box) && Same(late, box) && Same(late, coin));
	EXPECT_FALSE(earlyHatch.is_alive());
	EXPECT_FALSE(late.lookup("Shelf"));

	networking::Leave(early);
	worlds.Step(5);
	EXPECT_FALSE(early.lookup("Shelf"));
	// What is of the Level stays, out of the hands that were spawned.
	const flecs::entity left = early.lookup("Box");
	ASSERT_TRUE(left);
	EXPECT_LT(glm::distance(At(left), At(box)), 0.01F);
}

// A prefab's child that has been moved is still the one it was, however often it is replicated again. What is put under
// it stays where the Server has it when a Client sends it back to be destroyed with its root.
TEST_P(ReplicatedLinks, AMovedChildOfAPrefabIsBoundAgainAsItselfAndTakesNothingWithIt) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 20}}};
	flecs::world& server = worlds.Server();
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));

	const flecs::entity wagon = Spawn(server, "Wagon", {0.0F, 0.0F, 0.0F});
	const flecs::entity other = Spawn(server, "Wagon", {9.0F, 0.0F, 0.0F});
	const flecs::entity hatch = wagon.lookup("Hatch");
	worlds.Step(30);
	const flecs::entity ours = On(client, hatch);
	ASSERT_TRUE(ours);

	// Moved under another of its kind, which has a Hatch of its own, and replicated again.
	hatch.child_of(other);
	hatch.set<spatial::Transform>({.position = {0.0F, 2.0F, 0.0F}});
	worlds.Step(30);
	hatch.disable();
	worlds.Step(30);
	hatch.enable();
	ASSERT_TRUE(worlds.StepUntil([&] { return Same(client, hatch); }));
	EXPECT_EQ(On(client, hatch), ours);

	const flecs::entity lamp = Spawn(server, "Lamp", {0.0F, 0.0F, 0.0F});
	lamp.child_of(hatch);
	lamp.set<spatial::Transform>({.position = {0.0F, 1.0F, 0.0F}});
	ASSERT_TRUE(worlds.StepUntil([&] { return Same(client, lamp); }));
	hatch.disable();
	wagon.destruct();
	worlds.Step(90);
	ASSERT_TRUE(On(client, lamp));
	EXPECT_LT(glm::distance(At(On(client, lamp)), At(lamp)), 0.01F);
}

TEST_P(ReplicatedLinks, AnEntityFieldIsFilledWhenItsEntityArrivesAndEmptiedWhenItGoes) {
	NetworkTestWorlds worlds{Game, NetworkTestSettings{.network = {.lag = 40ms, .jitter = 35ms, .lossPercent = 20}}};
	flecs::world& server = worlds.Server();
	const flecs::entity holder = Spawn(server, "Crate", {0.0F, 0.0F, 0.0F});
	// Not replicated yet, so nothing can name it.
	const flecs::entity target = server.entity().is_a(server.lookup("Crate")).remove<Replicated>();
	const flecs::entity other = Spawn(server, "Crate", {1.0F, 0.0F, 0.0F});
	holder.set<Aim>({.target = target, .number = 12345});
	holder.set<Crew>({.members = {target, other}, .seats = {{target}}, .captain = {target}});
	worlds.Host({.encoding = GetParam()});
	flecs::world& client = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&client}));

	const auto named = [&](const flecs::entity expected) {
		const flecs::entity ours = On(client, holder);
		if (!ours || !ours.has<Aim>() || !ours.has<Crew>()) {
			return false;
		}
		const Crew& crew = ours.get<Crew>();
		return ours.get<Aim>().target.id() == expected.id()
			   && ours.get<Aim>().number == 12345
			   && crew.members.size() == 2
			   && crew.members[0].id() == expected.id()
			   && crew.members[1].id() == On(client, other).id()
			   && crew.seats.size() == 1
			   && crew.seats[0].rider.id() == expected.id()
			   && crew.captain.rider.id() == expected.id();
	};
	ASSERT_TRUE(worlds.StepUntil([&] { return named({}); }));
	const Seen before = client.get<Seen>();
	target.add<Replicated>();
	ASSERT_TRUE(worlds.StepUntil([&] { return On(client, target) && named(On(client, target)); }));
	EXPECT_GT(client.get<Seen>().aims, before.aims);
	EXPECT_GT(client.get<Seen>().crews, before.crews);

	// A late joiner is told of the holder before what it names.
	flecs::world& late = worlds.AddRemoteClient();
	ASSERT_TRUE(JoinAll(worlds, {&late}));
	ASSERT_TRUE(worlds.StepUntil([&] {
		const flecs::entity ours = On(late, holder);
		const flecs::entity expected = On(late, target);
		return ours
			   && expected
			   && ours.has<Aim>()
			   && ours.has<Crew>()
			   && ours.get<Aim>().target.id() == expected.id()
			   && ours.get<Crew>().captain.rider.id() == expected.id();
	}));

	target.destruct();
	ASSERT_TRUE(worlds.StepUntil([&] { return named({}); }));
}

// Rewrites the Server's word, as a Server that has gone wrong might: the entity with the Network Id `child` is said to
// be under `parent`. JSON only, and for ids of one digit.
class LyingTransport final : public networking::ITransport {
public:
	LyingTransport(std::shared_ptr<networking::ITransport> inner, std::shared_ptr<std::pair<char, char>> lie) :
			inner_(std::move(inner)), lie_(std::move(lie)) {}

	std::expected<networking::ConnectionId, std::string> Connect(const std::string_view address) override {
		return inner_->Connect(address);
	}
	void Send(
		const networking::ConnectionId to,
		const networking::Lane lane,
		const std::span<const std::byte> bytes
	) override {
		inner_->Send(to, lane, bytes);
	}
	void Disconnect(const networking::ConnectionId connection, const std::string_view reason) override {
		inner_->Disconnect(connection, reason);
	}
	[[nodiscard]] std::size_t
	LargestMessage(const networking::ConnectionId connection, const networking::Lane lane) const override {
		return inner_->LargestMessage(connection, lane);
	}
	[[nodiscard]] std::size_t Unacknowledged(const networking::ConnectionId connection) const override {
		return inner_->Unacknowledged(connection);
	}
	[[nodiscard]] std::optional<std::string> RemoteAddress(const networking::ConnectionId connection) const override {
		return inner_->RemoteAddress(connection);
	}
	std::vector<networking::TransportEvent> Poll() override {
		std::vector<networking::TransportEvent> events = inner_->Poll();
		for (auto& event : events) {
			auto* received = std::get_if<networking::Received>(&event);
			if (received == nullptr) {
				continue;
			}
			const std::string said = std::string{"\"parent\":"} + lie_->first;
			const auto bytes = std::as_bytes(std::span{said});
			const auto found = std::ranges::search(received->payload, bytes);
			if (lie_->first != 0 && !found.empty()) {
				*(found.end() - 1) = static_cast<std::byte>(lie_->second);
			}
		}
		return events;
	}

private:
	std::shared_ptr<networking::ITransport> inner_;
	std::shared_ptr<std::pair<char, char>> lie_;
};

TEST(ReplicatedLinkRules, AServerThatPutsAnEntityUnderItselfOrUnderWhatIsBelowItIsIgnoredOnce) {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	const flecs::entity outer = Spawn(server, "Crate", {1.0F, 0.0F, 0.0F});
	const flecs::entity inner = Spawn(server, "Crate", {2.0F, 0.0F, 0.0F});
	const flecs::entity other = Spawn(server, "Crate", {3.0F, 0.0F, 0.0F});
	worlds.Host({.encoding = MessageEncoding::Json});
	flecs::world& client = worlds.AddWorld();
	auto lie = std::make_shared<std::pair<char, char>>('\0', '\0');
	networking::JoinTarget target = worlds.Connection();
	target.transport = std::make_shared<LyingTransport>(target.transport, lie);
	networking::Join(client, std::move(target));
	ASSERT_TRUE(JoinAll(worlds, {&client}));
	ASSERT_TRUE(worlds.StepUntil([&] { return Same(client, outer) && Same(client, inner) && Same(client, other); }));
	inner.child_of(outer);
	ASSERT_TRUE(worlds.StepUntil([&] { return Same(client, inner); }));
	const auto digit = [](const flecs::entity e) {
		const auto id = static_cast<std::uint32_t>(e.get<NetworkIdentity>().id);
		EXPECT_LT(id, 10U);
		return static_cast<char>('0' + id);
	};

	const test_support::ScopedDefaultLogger log;
	const auto ignored = [&log] {
		const std::string text = log.Output();
		std::size_t count = 0;
		for (std::size_t at = text.find("under itself"); at != std::string::npos;
			 at = text.find("under itself", at + 1)) {
			++count;
		}
		return count;
	};
	// `other` under itself: it is told "under outer", and hears its own id.
	*lie = {digit(outer), digit(other)};
	other.child_of(outer);
	worlds.Step(60);
	EXPECT_EQ(ignored(), 1U);
	EXPECT_FALSE(On(client, other).parent());

	// `outer` under `inner`, which is under it: told "under other", it hears the id of `inner`.
	*lie = {'\0', '\0'};
	other.remove(flecs::ChildOf, flecs::Wildcard);
	worlds.Step(30);
	*lie = {digit(other), digit(inner)};
	outer.child_of(other);
	worlds.Step(60);
	EXPECT_EQ(ignored(), 2U);
	EXPECT_EQ(On(client, inner).parent(), On(client, outer));
}

} // namespace
