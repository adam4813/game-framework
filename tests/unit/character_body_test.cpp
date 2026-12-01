#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <tuple>
#include <utility>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

using engine::physics::CharacterMove;
using engine::physics::CharacterState;
using engine::physics::Gravity;
using engine::spatial::Transform;

namespace {

// The capsule's origin is at its feet: offset 1.0 lifts the center by half the height plus the radius.
// The floor's top face is at y = 0. character_body is authored before collision_shape, as the loader orders them.
constexpr auto kLevel = R"({"entities": [
	{"name": "Floor", "components": {
		"rigid_body": {"motion_type": "static", "mass": 0.0, "use_gravity": false},
		"collision_shape": {"type": "box", "box_half_extents": [20.0, 0.25, 20.0]},
		"transform": {"position": [0.0, -0.25, 0.0]}
	}},
	{"name": "Walker", "components": {
		"character_body": {},
		"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
		"transform": {"position": [0.0, 3.0, 0.0]}
	}}
]})";

struct CharacterWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	explicit CharacterWorld(const char* const level = kLevel) {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		engine::level::LoadLevelFromSource(World(), level);
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void Step(const int frames) const {
		for (int i = 0; i < frames; ++i) {
			engine::fixed_step::RunFrame(World(), 1.0F / 60.0F);
		}
	}
};

TEST(CharacterBody, FallsUnderWorldGravityAndLandsOnTheFloor) {
	const CharacterWorld w;
	w.Step(120);

	const auto walker = w.World().lookup("Walker");
	EXPECT_TRUE(walker.get<CharacterState>().grounded);
	EXPECT_NEAR(walker.get<Transform>().position.y, 0.0F, 0.05F);
}

TEST(CharacterBody, WalksAtTheRequestedPlanarVelocity) {
	const CharacterWorld w;
	w.Step(120);
	const auto walker = w.World().lookup("Walker");
	const float start_x = walker.get<Transform>().position.x;

	walker.set<CharacterMove>({.velocity = {2.0F, 0.0F, 0.0F}});
	w.Step(60);

	EXPECT_NEAR(walker.get<Transform>().position.x - start_x, 2.0F, 0.2F);
	EXPECT_TRUE(walker.get<CharacterState>().grounded);
}

TEST(CharacterBody, UnderZeroGravityLiftsOffTheFloorAtTheFullRequestedVelocity) {
	const CharacterWorld w;
	w.Step(120);
	const auto walker = w.World().lookup("Walker");
	ASSERT_TRUE(walker.get<CharacterState>().grounded);
	const glm::vec3 start = walker.get<Transform>().position;

	walker.set<Gravity>({.acceleration = glm::vec3{0.0F}});
	walker.set<CharacterMove>({.velocity = {1.0F, 2.0F, 0.0F}});
	w.Step(60);

	const glm::vec3 moved = walker.get<Transform>().position - start;
	EXPECT_NEAR(moved.x, 1.0F, 0.1F);
	EXPECT_NEAR(moved.y, 2.0F, 0.1F);
	EXPECT_FALSE(walker.get<CharacterState>().grounded);
}

TEST(CharacterBody, UnderZeroGravityHoldsStillWithoutACharacterMoveRatherThanDrifting) {
	const CharacterWorld w;
	const auto walker = w.World().lookup("Walker");
	walker.set<Gravity>({.acceleration = glm::vec3{0.0F}});
	// Already rising, as a Server correction might leave it: free movement doesn't carry that speed on.
	engine::physics::RestoreCharacter(walker, {0.0F, 3.0F, 0.0F}, {0.0F, 2.0F, 0.0F});

	w.Step(60);

	EXPECT_NEAR(walker.get<Transform>().position.y, 3.0F, 0.01F);
}

// The floor's entity origin is at y = 0, and its offset moves the box down so its top face is at y = 0, not 0.25.
TEST(CharacterBody, LandsOnAPrimitiveColliderAtItsAuthoredOffset) {
	const auto ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
	auto& world = *ctx->GetWorld();
	ctx->GetModuleRegistry().Import(world, {"physics"});
	engine::level::LoadLevelFromSource(world, R"({"entities": [
		{"name": "Floor", "components": {
			"rigid_body": {"motion_type": "static", "mass": 0.0, "use_gravity": false},
			"collision_shape": {"type": "box", "box_half_extents": [20.0, 0.25, 20.0], "offset": [0.0, -0.25, 0.0]},
			"transform": {"position": [0.0, 0.0, 0.0]}
		}},
		{"name": "Walker", "components": {
			"character_body": {},
			"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
			"transform": {"position": [0.0, 3.0, 0.0]}
		}}
	]})");
	for (int i = 0; i < 120; ++i) {
		engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
	}

	const auto walker = world.lookup("Walker");
	EXPECT_TRUE(walker.get<CharacterState>().grounded);
	EXPECT_NEAR(walker.get<Transform>().position.y, 0.0F, 0.05F);
}

TEST(CharacterBody, RotatingTheTransformNeverTeleportsButMovingItDoes) {
	const CharacterWorld w;
	w.Step(120);
	const auto walker = w.World().lookup("Walker");

	walker.get_mut<Transform>().rotation = {0.0F, 1.0F, 0.0F};
	w.Step(10);
	EXPECT_NEAR(walker.get<Transform>().position.y, 0.0F, 0.05F);

	walker.get_mut<Transform>().position = {5.0F, 3.0F, 0.0F};
	w.Step(1);
	EXPECT_NEAR(walker.get<Transform>().position.x, 5.0F, 0.05F);
	EXPECT_GT(walker.get<Transform>().position.y, 1.0F);
}

// A floor whose top face is at y = 0, a walker at the origin and a second character three meters along +x whose
// `inner_body` is `blocker_inner_body`.
std::string InnerBodyLevel(const bool blocker_inner_body) {
	return std::string{R"({"entities": [
		{"name": "Floor", "components": {
			"rigid_body": {"motion_type": "static"},
			"collision_shape": {"type": "box", "box_half_extents": [20.0, 0.25, 20.0]},
			"transform": {"position": [0.0, -0.25, 0.0]}
		}},
		{"name": "Walker", "components": {
			"character_body": {},
			"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
			"transform": {"position": [0.0, 0.0, 0.0]}
		}},
		{"name": "Blocker", "components": {
			"character_body": {"inner_body": )"}
		   + (blocker_inner_body ? "true" : "false")
		   + R"(},
			"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
			"transform": {"position": [3.0, 0.0, 0.0]}
		}}
	]})";
}

struct InnerBodyWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	explicit InnerBodyWorld(const bool blocker_inner_body) {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		engine::level::LoadLevelFromSource(World(), InnerBodyLevel(blocker_inner_body));
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void Step(const int frames) const {
		for (int i = 0; i < frames; ++i) {
			engine::fixed_step::RunFrame(World(), 1.0F / 60.0F);
		}
	}
};

// Walking into another character stops at touching capsules: centers one capsule diameter (1 m) apart.
TEST(CharacterBody, CharactersBlockEachOther) {
	const InnerBodyWorld w(true);
	const auto walker = w.World().lookup("Walker");
	walker.set<CharacterMove>({.velocity = {2.0F, 0.0F, 0.0F}});
	w.Step(120);

	EXPECT_NEAR(walker.get<Transform>().position.x, 2.0F, 0.1F);
}

// Characters collide through the backend's character-vs-character set, so the inner body isn't what blocks them.
TEST(CharacterBody, ACharacterWithoutAnInnerBodyStillBlocksAnotherCharacter) {
	const InnerBodyWorld w(false);
	const auto walker = w.World().lookup("Walker");
	walker.set<CharacterMove>({.velocity = {2.0F, 0.0F, 0.0F}});
	w.Step(120);

	EXPECT_NEAR(walker.get<Transform>().position.x, 2.0F, 0.1F);
}

// One character alone walks as far as its velocity says.
TEST(CharacterBody, ALoneCharacterWalksUnblocked) {
	const CharacterWorld w;
	w.Step(60); // land
	const auto walker = w.World().lookup("Walker");
	walker.set<CharacterMove>({.velocity = {2.0F, 0.0F, 0.0F}});
	w.Step(120);

	EXPECT_NEAR(walker.get<Transform>().position.x, 4.0F, 0.2F);
}

// Destroying a character takes it out of the collision set: the walker passes where it stood, and stepping on
// (with the dead character's Jolt object freed) touches no dangling pointer.
TEST(CharacterBody, ADestroyedCharacterNoLongerBlocks) {
	const InnerBodyWorld w(false);
	w.World().lookup("Blocker").destruct();
	const auto walker = w.World().lookup("Walker");
	walker.set<CharacterMove>({.velocity = {2.0F, 0.0F, 0.0F}});
	w.Step(120);

	EXPECT_NEAR(walker.get<Transform>().position.x, 4.0F, 0.2F);
}

} // namespace

namespace {

// A wall whose +x face is at x = 0, and a walker above it. Under gravity along -x the wall is the floor.
constexpr auto kSidewaysLevel = R"({"entities": [
	{"name": "Wall", "components": {
		"rigid_body": {"motion_type": "static", "mass": 0.0, "use_gravity": false},
		"collision_shape": {"type": "box", "box_half_extents": [0.25, 20.0, 20.0]},
		"transform": {"position": [-0.25, 0.0, 0.0]}
	}},
	{"name": "Walker", "components": {
		"character_body": {},
		"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
		"transform": {"position": [3.0, 0.0, 0.0]}
	}}
]})";

// Peak height above the floor reached by a grounded walker that requests `jump_speed`, and whether it landed again.
struct JumpResult {
	float peak{0.0F};
	bool landed{false};
};

JumpResult JumpOnce(const CharacterWorld& w, const flecs::entity walker, const float jump_speed) {
	walker.set<CharacterMove>({.jump_speed = jump_speed});
	JumpResult result;
	for (int i = 0; i < 120; ++i) {
		w.Step(1);
		result.peak = std::max(result.peak, walker.get<Transform>().position.y);
		if (i > 5 && walker.get<CharacterState>().grounded) {
			result.landed = true;
			break;
		}
	}
	return result;
}

} // namespace

TEST(CharacterJump, AGroundedCharacterLeavesTheGroundAndLandsAgain) {
	const CharacterWorld w;
	w.Step(120);
	const auto walker = w.World().lookup("Walker");
	ASSERT_TRUE(walker.get<CharacterState>().grounded);

	const JumpResult result = JumpOnce(w, walker, 5.0F);

	// v^2 / 2g = 1.27 m
	EXPECT_NEAR(result.peak, 1.27F, 0.15F);
	EXPECT_TRUE(result.landed);
	EXPECT_NEAR(walker.get<Transform>().position.y, 0.0F, 0.05F);
	EXPECT_FLOAT_EQ(walker.get<CharacterMove>().jump_speed, 0.0F); // consumed
}

TEST(CharacterJump, ARequestWhileAirborneDoesNothing) {
	const CharacterWorld w;
	w.Step(10); // still falling from y = 3
	const auto walker = w.World().lookup("Walker");
	ASSERT_FALSE(walker.get<CharacterState>().grounded);
	const float vy_before = walker.get<CharacterState>().velocity.y;

	walker.set<CharacterMove>({.jump_speed = 5.0F});
	w.Step(1);

	EXPECT_LT(walker.get<CharacterState>().velocity.y, vy_before); // still accelerating downward
	EXPECT_FLOAT_EQ(walker.get<CharacterMove>().jump_speed, 0.0F); // spent, not saved for the landing
	w.Step(120);
	EXPECT_TRUE(walker.get<CharacterState>().grounded);
	EXPECT_NEAR(walker.get<Transform>().position.y, 0.0F, 0.05F); // it didn't jump on landing
}

TEST(CharacterJump, GoesAlongUpWhenGravityPointsOffWorldY) {
	const CharacterWorld w(kSidewaysLevel);
	const auto walker = w.World().lookup("Walker");
	walker.set<Gravity>({.acceleration = {-9.81F, 0.0F, 0.0F}});
	w.Step(120);
	ASSERT_TRUE(walker.get<CharacterState>().grounded);
	ASSERT_NEAR(walker.get<Transform>().position.x, 0.0F, 0.05F);

	walker.set<CharacterMove>({.jump_speed = 5.0F});
	float peak_x = 0.0F;
	float max_off_axis = 0.0F;
	for (int i = 0; i < 30; ++i) {
		w.Step(1);
		const glm::vec3 p = walker.get<Transform>().position;
		peak_x = std::max(peak_x, p.x);
		max_off_axis = std::max({max_off_axis, std::abs(p.y), std::abs(p.z)});
	}

	EXPECT_NEAR(peak_x, 1.27F, 0.15F);
	EXPECT_LT(max_off_axis, 0.05F);
}

// Free movement started by a FixedStep system earlier in the Tick (adding a zero Gravity and an upward CharacterMove to a
// grounded character) reaches that Tick's PhysicsStep: the character rises on that Tick, where StepCharacterTick, which
// sees the components at once, puts it too.
TEST(CharacterBody, ComponentsAddedEarlierInTheTickReachThatTicksStep) {
	static constexpr glm::vec3 kRise{0.0F, 7.5F, 0.0F};
	const CharacterWorld ticked;
	const CharacterWorld replayed;
	ticked.Step(120);
	replayed.Step(120);
	const auto walker = ticked.World().lookup("Walker");
	const auto twin = replayed.World().lookup("Walker");
	ASSERT_TRUE(walker.get<CharacterState>().grounded);
	ASSERT_FALSE(walker.has<Gravity>());
	ASSERT_FALSE(walker.has<CharacterMove>());
	const float start_y = walker.get<Transform>().position.y;

	bool done = false;
	std::ignore = ticked.World()
					  .system("StartFlying")
					  .kind(flecs::PreUpdate)
					  .write<Gravity>() // without these the pipeline doesn't merge before PhysicsStep: one Tick late
					  .write<CharacterMove>()
					  .run([walker, &done](flecs::iter& it) {
						  while (it.next()) {}
						  if (std::exchange(done, true)) return;
						  walker.set<Gravity>({.acceleration = glm::vec3{0.0F}});
						  walker.set<CharacterMove>({.velocity = kRise});
					  })
					  .add<engine::ecs::FixedStep>();
	engine::fixed_step::RunTick(ticked.World());

	twin.set<Gravity>({.acceleration = glm::vec3{0.0F}});
	twin.set<CharacterMove>({.velocity = kRise});
	engine::physics::StepCharacterTick(twin);

	EXPECT_NEAR(walker.get<Transform>().position.y - start_y, kRise.y / 60.0F, 1e-3F);
	EXPECT_NEAR(walker.get<Transform>().position.y, twin.get<Transform>().position.y, 1e-4F);
	EXPECT_NEAR(walker.get<CharacterState>().velocity.y, twin.get<CharacterState>().velocity.y, 1e-4F);
}
