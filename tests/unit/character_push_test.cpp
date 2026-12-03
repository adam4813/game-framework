#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "engine/physics/jolt/jolt_backend.hpp"

using engine::physics::CharacterMove;
using engine::physics::JoltBackend;
using engine::spatial::Transform;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
constexpr float kWalkSpeed = 2.0F;

// A floor with its top at y = 0, a walker on it at x = 0 and a crate resting one meter ahead. The capsule's origin is
// at its feet.
std::string Level(const float push_strength, const float crate_mass) {
	return R"({"entities": [
	{"name": "Floor", "components": {
		"rigid_body": {"motion_type": "static", "mass": 0.0, "use_gravity": false},
		"collision_shape": {"type": "box", "box_half_extents": [20.0, 0.25, 20.0]},
		"transform": {"position": [0.0, -0.25, 0.0]}
	}},
	{"name": "Walker", "components": {
		"character_body": {"push_strength": )"
		   + std::to_string(push_strength)
		   + R"(},
		"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
		"transform": {"position": [0.0, 0.0, 0.0]}
	}},
	{"name": "Crate", "components": {
		"rigid_body": {"motion_type": "dynamic", "mass": )"
		   + std::to_string(crate_mass)
		   + R"(},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [1.5, 0.5, 0.0]}
	}}
]})";
}

struct PushWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	PushWorld(const float push_strength, const float crate_mass) {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		engine::level::LoadLevelFromSource(World(), Level(push_strength, crate_mass));
		Step(30); // settle
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] flecs::entity Walker() const { return World().lookup("Walker"); }
	[[nodiscard]] float CrateX() const {
		return World().get_mut<JoltBackend>().GetPhysicsSyncResult(World().lookup("Crate").id()).position.x;
	}

	void Step(const int frames) const {
		for (int i = 0; i < frames; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}
	void WalkForward(const int frames) const {
		Walker().set<CharacterMove>({.velocity = {kWalkSpeed, 0.0F, 0.0F}});
		Step(frames);
	}
};

TEST(CharacterPush, WalkingIntoACrateMovesItWithAStrength) {
	const PushWorld w(1000.0F, 10.0F);
	const float before = w.CrateX();
	w.WalkForward(90);
	EXPECT_GT(w.CrateX(), before + 1.0F);
}

TEST(CharacterPush, ZeroStrengthLeavesTheCrateAnObstacle) {
	const PushWorld w(0.0F, 10.0F);
	const float before = w.CrateX();
	w.WalkForward(90);
	EXPECT_NEAR(w.CrateX(), before, 0.05F);
	// The character is stopped by the crate.
	EXPECT_LT(w.Walker().get<Transform>().position.x, 0.6F);
}

// The push can't give the crate more than strength * time of impulse, so it can't have moved further than a body
// accelerated by strength / mass, however hard the character walks.
TEST(CharacterPush, ThePushIsClampedToTheStrength) {
	constexpr float kStrength = 50.0F;
	constexpr float kMass = 500.0F;
	const PushWorld w(kStrength, kMass);
	const float before = w.CrateX();
	constexpr int kFrames = 120;
	w.WalkForward(kFrames);

	constexpr float kTime = kFrames * kTickDt;
	const float limit = 0.5F * (kStrength / kMass) * kTime * kTime;
	EXPECT_LE(w.CrateX() - before, limit + 0.01F);
}

// A replayed step moves the character only: pushing changes other bodies' state, which replay doesn't restore.
TEST(CharacterPush, ReplayThroughStepCharacterTickPushesNothing) {
	const PushWorld w(1000.0F, 10.0F);
	const auto walker = w.Walker();
	const float before = w.CrateX();
	const glm::vec3 crate_velocity =
		w.World().get_mut<JoltBackend>().GetPhysicsSyncResult(w.World().lookup("Crate").id()).linear_velocity;

	walker.set<CharacterMove>({.velocity = {kWalkSpeed, 0.0F, 0.0F}});
	for (int i = 0; i < 90; ++i) {
		engine::physics::StepCharacterTick(walker);
	}

	EXPECT_EQ(w.CrateX(), before);
	EXPECT_EQ(
		w.World().get_mut<JoltBackend>().GetPhysicsSyncResult(w.World().lookup("Crate").id()).linear_velocity,
		crate_velocity
	);
	EXPECT_LT(walker.get<Transform>().position.x, 0.6F); // the crate still blocks the replayed walker
}
} // namespace
