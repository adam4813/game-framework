#include <algorithm>
#include <memory>
#include <tuple>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "engine/physics/jolt/jolt_backend.hpp"

using engine::physics::CharacterMove;
using engine::physics::CharacterState;
using engine::physics::JoltBackend;
using engine::spatial::Transform;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
constexpr float kGravity = -9.81F;

// A floor whose top face is at y = 0, a walker that lands on it, and two bodies falling beside it: a second character
// and a dynamic crate. The capsule's origin is at its feet.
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
	}},
	{"name": "Other", "components": {
		"character_body": {},
		"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
		"transform": {"position": [5.0, 30.0, 0.0]}
	}},
	{"name": "Crate", "components": {
		"rigid_body": {"motion_type": "dynamic", "mass": 1.0},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [-5.0, 30.0, 0.0]}
	}}
]})";

struct ReplayWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	ReplayWorld() {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		engine::level::LoadLevelFromSource(World(), kLevel);
		// Two seconds: the walker lands; Other and the crate are still falling.
		for (int i = 0; i < 120; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] flecs::entity Walker() const { return World().lookup("Walker"); }
	[[nodiscard]] JoltBackend& Backend() const { return World().get_mut<JoltBackend>(); }
};

// The prediction flow: put the character back where the server had it, airborne and falling, then step it once.
TEST(CharacterReplay, RestoredPositionAndVelocityDriveTheNextStep) {
	const ReplayWorld w;
	const auto walker = w.Walker();
	ASSERT_TRUE(walker.get<CharacterState>().grounded);

	engine::physics::RestoreCharacter(walker, {0.0F, 2.0F, 0.0F}, {0.0F, -2.0F, 0.0F});
	EXPECT_FALSE(w.Backend().GetCharacterSyncResult(walker.id()).grounded);

	engine::physics::StepCharacterTick(walker);

	// Falling at 2 m/s plus one Tick of gravity: y = 2 + (-2 + g * dt) * dt.
	const float expected_y = 2.0F + (-2.0F + kGravity * kTickDt) * kTickDt;
	EXPECT_NEAR(walker.get<Transform>().position.y, expected_y, 1e-3F);
	EXPECT_FALSE(walker.get<CharacterState>().grounded);
	EXPECT_NEAR(walker.get<CharacterState>().velocity.y, -2.0F + kGravity * kTickDt, 1e-3F);
}

// The components match the restored state at once, before any step writes them.
TEST(CharacterReplay, RestoringWritesTheStateToTheCharactersComponents) {
	const ReplayWorld w;
	const auto walker = w.Walker();
	ASSERT_TRUE(walker.get<CharacterState>().grounded);

	engine::physics::RestoreCharacter(walker, {4.0F, 2.0F, -1.0F}, {1.0F, -2.0F, 0.5F});

	EXPECT_NEAR(walker.get<Transform>().position.x, 4.0F, 1e-5F);
	EXPECT_NEAR(walker.get<Transform>().position.y, 2.0F, 1e-5F);
	EXPECT_NEAR(walker.get<Transform>().position.z, -1.0F, 1e-5F);
	const auto& state = walker.get<CharacterState>();
	EXPECT_FALSE(state.grounded); // 2 m above the floor
	EXPECT_NEAR(state.velocity.x, 1.0F, 1e-5F);
	EXPECT_NEAR(state.velocity.y, -2.0F, 1e-5F);
	EXPECT_NEAR(state.velocity.z, 0.5F, 1e-5F);
}

// A restored character isn't taken for a teleport: the next Tick steps it from where it was put, not from where the
// Transform held it before the restore.
TEST(CharacterReplay, TheTickAfterARestoreStepsFromTheRestoredPosition) {
	const ReplayWorld w;
	const auto walker = w.Walker();
	ASSERT_NEAR(walker.get<Transform>().position.x, 0.0F, 1e-3F);

	engine::physics::RestoreCharacter(walker, {10.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F});
	engine::fixed_step::RunTick(w.World());

	const glm::vec3 feet = walker.get<Transform>().position;
	EXPECT_NEAR(feet.x, 10.0F, 1e-3F);
	EXPECT_NEAR(feet.y, 0.0F, 0.01F);
	EXPECT_TRUE(walker.get<CharacterState>().grounded);
}

// The supported in-Tick replay: an immediate system at the start of the Tick, deferral suspended so the new
// CharacterMove reaches the step, restores and replays; then PhysicsStep steps the character once more from where the
// replay left it.
TEST(CharacterReplay, AnImmediateSystemBeforePhysicsStepCanRestoreAndReplay) {
	const ReplayWorld w;
	const auto walker = w.Walker();
	int runs = 0;
	std::ignore = w.World()
					  .system("ReplayAtTickStart")
					  .kind(flecs::OnLoad)
					  .immediate()
					  .run([walker, &runs](flecs::iter& it) {
						  while (it.next()) {}
						  if (runs++ > 0) return;
						  it.world().defer_suspend();
						  engine::physics::RestoreCharacter(walker, {0.0F, 2.0F, 0.0F}, {0.0F, -2.0F, 0.0F});
						  walker.set<CharacterMove>({.velocity = {3.0F, 0.0F, 0.0F}});
						  engine::physics::StepCharacterTick(walker);
						  it.world().defer_resume();
					  })
					  .add<engine::ecs::FixedStep>();

	engine::fixed_step::RunTick(w.World());

	// Two Ticks of falling from 2 m at -2 m/s (the replayed one, then PhysicsStep's), and two of moving at 3 m/s:
	// v1 = -2 + g dt, v2 = v1 + g dt, y = 2 + (v1 + v2) dt.
	const float v1 = -2.0F + kGravity * kTickDt;
	const float v2 = v1 + kGravity * kTickDt;
	const glm::vec3 feet = walker.get<Transform>().position;
	EXPECT_EQ(runs, 1);
	EXPECT_NEAR(feet.x, 2.0F * 3.0F * kTickDt, 1e-3F);
	EXPECT_NEAR(feet.y, 2.0F + (v1 + v2) * kTickDt, 1e-3F);
	EXPECT_NEAR(walker.get<CharacterState>().velocity.y, v2, 1e-3F);
}

TEST(CharacterReplay, SteppingOneCharacterLeavesTheRestOfTheWorldAlone) {
	const ReplayWorld w;
	const auto walker = w.Walker();
	const auto other = w.World().lookup("Other");
	const auto crate = w.World().lookup("Crate");
	const glm::vec3 other_before = other.get<Transform>().position;
	const glm::vec3 crate_before = w.Backend().GetPhysicsSyncResult(crate.id()).position;
	const uint64_t tick_before = w.World().get<engine::fixed_step::FixedStepState>().tick;

	walker.set<CharacterMove>({.velocity = {3.0F, 0.0F, 0.0F}});
	engine::physics::StepCharacterTick(walker);

	EXPECT_NEAR(walker.get<Transform>().position.x, 3.0F * kTickDt, 1e-3F);
	EXPECT_EQ(other.get<Transform>().position, other_before);
	EXPECT_EQ(w.Backend().GetCharacterSyncResult(other.id()).position, other_before);
	EXPECT_EQ(w.Backend().GetPhysicsSyncResult(crate.id()).position, crate_before);
	EXPECT_EQ(w.World().get<engine::fixed_step::FixedStepState>().tick, tick_before);
}

// The replayed walker runs into the other character where it stands now, and the other one doesn't move.
TEST(CharacterReplay, AReplayedCharacterIsBlockedByAnotherCharacterWithoutMovingIt) {
	const ReplayWorld w;
	const auto walker = w.Walker();
	const auto other = w.World().lookup("Other");
	w.Backend().SetCharacterPosition(other.id(), {2.0F, 0.0F, 0.0F});
	other.set<Transform>({.position = {2.0F, 0.0F, 0.0F}});
	engine::physics::RestoreCharacter(walker, {0.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F});
	const glm::vec3 other_before = w.Backend().GetCharacterSyncResult(other.id()).position;

	walker.set<CharacterMove>({.velocity = {5.0F, 0.0F, 0.0F}});
	for (int i = 0; i < 90; ++i) {
		engine::physics::StepCharacterTick(walker);
	}

	EXPECT_NEAR(walker.get<Transform>().position.x, 1.0F, 0.1F); // capsule centers one diameter apart
	EXPECT_EQ(w.Backend().GetCharacterSyncResult(other.id()).position, other_before);
}

// A correction moves the character's inner body with it, so rays find the character where the replay left it.
TEST(CharacterReplay, RaycastsHitAReplayedCharacterAtItsCorrectedPosition) {
	const ReplayWorld w;
	const auto walker = w.Walker();
	ASSERT_TRUE(walker.get<CharacterState>().grounded);

	engine::physics::RestoreCharacter(walker, {10.0F, 0.0F, 0.0F}, {0.0F, 0.0F, 0.0F});
	walker.set<CharacterMove>({.velocity = {0.0F, 0.0F, 3.0F}});
	for (int i = 0; i < 20; ++i) {
		engine::physics::StepCharacterTick(walker);
	}

	// A third of a second at 3 m/s along z: the capsule (radius 0.5, center 1 m above the feet) is near z = 1.
	const glm::vec3 feet = walker.get<Transform>().position;
	ASSERT_NEAR(feet.x, 10.0F, 1e-3F);
	ASSERT_NEAR(feet.z, 1.0F, 0.05F);
	const engine::physics::Ray across{
		.origin = {5.0F, feet.y + 1.0F, feet.z},
		.direction = {1.0F, 0.0F, 0.0F},
		.max_distance = 10.0F
	};
	const auto hit = engine::physics::Raycast(w.World(), across);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, walker.id());
	EXPECT_NEAR(hit->distance, 4.5F, 0.01F);

	// Nothing is left where the walker stood before the correction.
	EXPECT_FALSE(
		engine::physics::Raycast(
			w.World(),
			{.origin = {-5.0F, 1.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 10.0F}
		)
	);
}

// Replaying a character must land where the Tick put it, or a prediction drifts from what the fixed step would do.
TEST(CharacterReplay, AStepLandsWhereATickWould) {
	const ReplayWorld ticked;
	const ReplayWorld replayed;
	for (const ReplayWorld* w : {&ticked, &replayed}) {
		w->Walker().set<CharacterMove>({.velocity = {2.0F, 0.0F, 1.0F}});
	}

	for (int i = 0; i < 30; ++i) {
		engine::fixed_step::RunTick(ticked.World());
		engine::physics::StepCharacterTick(replayed.Walker());
	}

	const glm::vec3 ticked_position = ticked.Walker().get<Transform>().position;
	const glm::vec3 replayed_position = replayed.Walker().get<Transform>().position;
	EXPECT_NEAR(ticked_position.x, 1.0F, 0.05F); // half a second at 2 m/s
	EXPECT_NEAR(replayed_position.x, ticked_position.x, 1e-5F);
	EXPECT_NEAR(replayed_position.y, ticked_position.y, 1e-5F);
	EXPECT_NEAR(replayed_position.z, ticked_position.z, 1e-5F);
	EXPECT_EQ(replayed.Walker().get<CharacterState>().grounded, ticked.Walker().get<CharacterState>().grounded);
}

// The jump request goes through the same step either way, and a replay consumes it as a Tick does.
TEST(CharacterReplay, AStepReproducesTheJumpATickMakes) {
	const ReplayWorld ticked;
	const ReplayWorld replayed;
	for (const ReplayWorld* w : {&ticked, &replayed}) {
		ASSERT_TRUE(w->Walker().get<CharacterState>().grounded);
		w->Walker().set<CharacterMove>({.velocity = {1.0F, 0.0F, 0.0F}, .jump_speed = 5.0F});
	}

	float peak = 0.0F;
	for (int i = 0; i < 20; ++i) {
		engine::fixed_step::RunTick(ticked.World());
		engine::physics::StepCharacterTick(replayed.Walker());
		const glm::vec3 a = ticked.Walker().get<Transform>().position;
		const glm::vec3 b = replayed.Walker().get<Transform>().position;
		EXPECT_NEAR(b.x, a.x, 1e-5F);
		EXPECT_NEAR(b.y, a.y, 1e-5F);
		EXPECT_NEAR(b.z, a.z, 1e-5F);
		EXPECT_EQ(replayed.Walker().get<CharacterState>().grounded, ticked.Walker().get<CharacterState>().grounded);
		peak = std::max(peak, a.y);
	}
	EXPECT_GT(peak, 0.5F); // it did jump
	EXPECT_FLOAT_EQ(replayed.Walker().get<CharacterMove>().jump_speed, 0.0F);
	EXPECT_FLOAT_EQ(ticked.Walker().get<CharacterMove>().jump_speed, 0.0F);
}

} // namespace
