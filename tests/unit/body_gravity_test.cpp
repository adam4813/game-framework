#include <memory>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

using engine::physics::Gravity;
using engine::physics::MotionType;
using engine::physics::PhysicsVelocity;
using engine::physics::RigidBody;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
constexpr float kWorldGravity = -9.81F;

// Free-floating bodies with no damping, so velocity is acceleration times time. Sideways has a Gravity pointing +X,
// Plain has none, Heavy has a mass of 10 and a gravity_scale of 2 on top of its own Gravity, Anchored is kinematic.
constexpr auto kLevel = R"({"entities": [
	{"name": "Sideways", "components": {
		"rigid_body": {"motion_type": "dynamic", "linear_damping": 0.0, "angular_damping": 0.0},
		"gravity": {"acceleration": [4.0, 0.0, 0.0]},
		"collision_shape": {"type": "sphere", "sphere_radius": 0.5},
		"transform": {"position": [0.0, 50.0, 0.0]}
	}},
	{"name": "Plain", "components": {
		"rigid_body": {"motion_type": "dynamic", "linear_damping": 0.0, "angular_damping": 0.0},
		"collision_shape": {"type": "sphere", "sphere_radius": 0.5},
		"transform": {"position": [10.0, 50.0, 0.0]}
	}},
	{"name": "Heavy", "components": {
		"rigid_body": {"motion_type": "dynamic", "mass": 10.0, "gravity_scale": 2.0, "linear_damping": 0.0,
			"angular_damping": 0.0},
		"gravity": {"acceleration": [0.0, 0.0, 3.0]},
		"collision_shape": {"type": "sphere", "sphere_radius": 0.5},
		"transform": {"position": [20.0, 50.0, 0.0]}
	}},
	{"name": "Anchored", "components": {
		"rigid_body": {"motion_type": "kinematic"},
		"gravity": {"acceleration": [4.0, 0.0, 0.0]},
		"collision_shape": {"type": "sphere", "sphere_radius": 0.5},
		"transform": {"position": [30.0, 50.0, 0.0]}
	}}
]})";

struct GravityWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	GravityWorld() {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		engine::level::LoadLevelFromSource(World(), kLevel);
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void Ticks(const int count) const {
		for (int i = 0; i < count; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}

	[[nodiscard]] glm::vec3 Velocity(const char* const name) const {
		return World().lookup(name).get<PhysicsVelocity>().linear;
	}
};

constexpr int kTicks = 30; // 0.5 s

} // namespace

TEST(BodyGravity, ABodyWithGravityAcceleratesByItInsteadOfTheWorldGravity) {
	const GravityWorld w;
	w.Ticks(kTicks);

	const glm::vec3 v = w.Velocity("Sideways");
	EXPECT_NEAR(v.x, 4.0F * kTicks * kTickDt, 0.05F);
	EXPECT_NEAR(v.y, 0.0F, 0.05F);
}

TEST(BodyGravity, ABodyWithoutGravityStillFallsByTheWorldGravity) {
	const GravityWorld w;
	w.Ticks(kTicks);

	const glm::vec3 v = w.Velocity("Plain");
	EXPECT_NEAR(v.y, kWorldGravity * kTicks * kTickDt, 0.05F);
	EXPECT_NEAR(v.x, 0.0F, 0.01F);
}

TEST(BodyGravity, TheAccelerationIsIndependentOfMassAndScalesWithGravityScale) {
	const GravityWorld w;
	w.Ticks(kTicks);

	const glm::vec3 v = w.Velocity("Heavy");
	EXPECT_NEAR(v.z, 2.0F * 3.0F * kTicks * kTickDt, 0.05F);
	EXPECT_NEAR(v.y, 0.0F, 0.05F);
}

TEST(BodyGravity, ChangingGravityOnALiveBodyChangesItsAccelerationOnTheNextStep) {
	const GravityWorld w;
	w.Ticks(kTicks);
	const glm::vec3 before = w.Velocity("Sideways");

	w.World().lookup("Sideways").set<Gravity>({.acceleration = {0.0F, 6.0F, 0.0F}});
	w.Ticks(kTicks);

	const glm::vec3 after = w.Velocity("Sideways");
	EXPECT_NEAR(after.x, before.x, 0.05F);
	EXPECT_NEAR(after.y, 6.0F * kTicks * kTickDt, 0.05F);
}

TEST(BodyGravity, RemovingGravityReturnsTheBodyToTheWorldGravity) {
	const GravityWorld w;
	w.Ticks(kTicks);
	const glm::vec3 before = w.Velocity("Sideways");

	w.World().lookup("Sideways").remove<Gravity>();
	w.Ticks(kTicks);

	const glm::vec3 after = w.Velocity("Sideways");
	EXPECT_NEAR(after.x, before.x, 0.05F);
	EXPECT_NEAR(after.y, kWorldGravity * kTicks * kTickDt, 0.05F);
}

TEST(BodyGravity, AddingGravityToALiveBodyTakesItOffTheWorldGravity) {
	const GravityWorld w;
	w.Ticks(kTicks);
	const glm::vec3 before = w.Velocity("Plain");

	w.World().lookup("Plain").set<Gravity>({.acceleration = {0.0F, 0.0F, -5.0F}});
	w.Ticks(kTicks);

	const glm::vec3 after = w.Velocity("Plain");
	EXPECT_NEAR(after.y, before.y, 0.05F);
	EXPECT_NEAR(after.z, -5.0F * kTicks * kTickDt, 0.05F);
}

TEST(BodyGravity, AKinematicBodyIgnoresGravity) {
	const GravityWorld w;
	w.Ticks(kTicks);

	// A kinematic body has no PhysicsVelocity; it stays where it was put.
	EXPECT_NEAR(w.World().lookup("Anchored").get<engine::spatial::Transform>().position.x, 30.0F, kTickDt);
}

TEST(BodyGravity, AChangedRigidBodyKeepsTheBodyOnItsOwnGravity) {
	const GravityWorld w;
	w.Ticks(5);
	w.World()
		.lookup("Sideways")
		.set<RigidBody>(
			{.motion_type = MotionType::Dynamic, .linear_damping = 0.0F, .angular_damping = 0.0F, .friction = 0.3F}
		);
	const glm::vec3 before = w.Velocity("Sideways");
	w.Ticks(kTicks);

	const glm::vec3 after = w.Velocity("Sideways");
	EXPECT_NEAR(after.y, before.y, 0.05F);
	EXPECT_NEAR(after.x - before.x, 4.0F * kTicks * kTickDt, 0.05F);
}
