#include <algorithm>
#include <array>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "engine/engine.hpp"

using engine::physics::CollisionLayer;
using engine::physics::LayerBit;
using engine::physics::Ray;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
constexpr float kTolerance = 1e-3F;
// Shape casts converge iteratively, so their distances are compared more loosely than a ray's.
constexpr float kCastTolerance = 0.01F;

// The raycast test's level: a floor whose top face is at y = 0, a row of 1 m boxes centered on the line y = 1, z = 0
// (Near at x = 0, Far at x = 4, an Enemy at x = 8, a Trigger at x = 12), and two characters standing on the floor at
// z = 6 (Walker, with an inner body) and z = 9 (Ghost, without). Character origins are at their feet; their capsules
// (radius 0.5) span y = 0..2.
constexpr auto kLevel = R"({"entities": [
	{"name": "Floor", "components": {
		"rigid_body": {"motion_type": "static"},
		"collision_shape": {"type": "box", "box_half_extents": [50.0, 0.25, 50.0]},
		"transform": {"position": [0.0, -0.25, 0.0]}
	}},
	{"name": "Near", "components": {
		"rigid_body": {"motion_type": "static", "layer": "obstacle"},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [0.0, 1.0, 0.0]}
	}},
	{"name": "Far", "components": {
		"rigid_body": {"motion_type": "static", "layer": "obstacle"},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [4.0, 1.0, 0.0]}
	}},
	{"name": "Enemy", "components": {
		"rigid_body": {"motion_type": "kinematic", "layer": "enemy", "use_gravity": false},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [8.0, 1.0, 0.0]}
	}},
	{"name": "Trigger", "components": {
		"rigid_body": {"motion_type": "static", "layer": "trigger"},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [12.0, 1.0, 0.0]}
	}},
	{"name": "Walker", "components": {
		"character_body": {},
		"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
		"transform": {"position": [0.0, 0.0, 6.0]}
	}},
	{"name": "Ghost", "components": {
		"character_body": {"inner_body": false},
		"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
		"transform": {"position": [0.0, 0.0, 9.0]}
	}}
]})";

struct QueryWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	QueryWorld() {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		engine::level::LoadLevelFromSource(World(), kLevel);
		// A few Ticks so the characters reach their authored spots and settle on the floor.
		for (int i = 0; i < 10; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] flecs::entity_t Id(const char* name) const { return World().lookup(name).id(); }

	// The named entities' ids, sorted, as the overlap queries return them.
	[[nodiscard]] std::vector<flecs::entity_t> Ids(const std::initializer_list<const char*> names) const {
		std::vector<flecs::entity_t> ids;
		for (const char* name : names) {
			ids.push_back(Id(name));
		}
		std::ranges::sort(ids);
		return ids;
	}
};

// Along +x at box height, starting left of Near.
constexpr Ray kAlongRow{.origin = {-4.0F, 1.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 100.0F};

// --- SphereCast / CapsuleCast ---

TEST(PhysicsShapeCast, SphereCastReportsTheFirstBodyItsSphereTouches) {
	const QueryWorld w;
	const auto hit = engine::physics::SphereCast(w.World(), kAlongRow, 0.25F);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, w.Id("Near"));
	// The sphere's center stops a radius short of Near's left face at x = -0.5.
	EXPECT_NEAR(hit->distance, 3.25F, kCastTolerance);
	EXPECT_NEAR(hit->hit_point.x, -0.5F, kCastTolerance);
	EXPECT_NEAR(hit->hit_point.y, 1.0F, kCastTolerance);
	EXPECT_NEAR(hit->normal.x, -1.0F, kCastTolerance);
}

TEST(PhysicsShapeCast, ASphereHitsWhatARayAlongItsCenterMisses) {
	const QueryWorld w;
	// One meter to the side of the row: a ray passes Near's face at z = 0.5, a sphere of radius 0.6 clips it.
	const Ray beside{.origin = {-4.0F, 1.0F, 1.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 6.0F};
	EXPECT_FALSE(engine::physics::Raycast(w.World(), beside));

	const auto hit = engine::physics::SphereCast(w.World(), beside, 0.6F);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, w.Id("Near"));
	// It first touches Near's edge at (-0.5, 1, 0.5), when the center is sqrt(0.6^2 - 0.5^2) short of x = -0.5.
	EXPECT_NEAR(hit->distance, 3.5F - 0.3317F, kCastTolerance);
	EXPECT_NEAR(hit->hit_point.z, 0.5F, kCastTolerance);
}

TEST(PhysicsShapeCast, ACastThatReachesNothingMisses) {
	const QueryWorld w;
	EXPECT_FALSE(
		engine::physics::SphereCast(
			w.World(),
			{.origin = {2.0F, 5.0F, 0.0F}, .direction = {0.0F, 1.0F, 0.0F}, .max_distance = 10.0F},
			0.5F
		)
	);
	// Short of Near: the sphere would touch it at 3.25.
	EXPECT_FALSE(
		engine::physics::SphereCast(
			w.World(),
			{.origin = kAlongRow.origin, .direction = kAlongRow.direction, .max_distance = 3.0F},
			0.25F
		)
	);
}

TEST(PhysicsShapeCast, DegenerateCastsHitNothing) {
	const QueryWorld w;
	const Ray zero_direction{.origin = {-4.0F, 1.0F, 0.0F}, .direction = {0.0F, 0.0F, 0.0F}};
	const Ray zero_length{.origin = {-4.0F, 1.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 0.0F};
	EXPECT_FALSE(engine::physics::SphereCast(w.World(), zero_direction, 0.25F));
	EXPECT_FALSE(engine::physics::SphereCast(w.World(), zero_length, 0.25F));
	EXPECT_FALSE(engine::physics::SphereCast(w.World(), kAlongRow, 0.0F));
	EXPECT_FALSE(engine::physics::CapsuleCast(w.World(), kAlongRow, -1.0F, 1.0F));
	EXPECT_FALSE(engine::physics::CapsuleCast(w.World(), kAlongRow, 0.25F, -1.0F));
}

TEST(PhysicsShapeCast, StartingInsideABodyHitsItAtDistanceZero) {
	const QueryWorld w;
	const auto hit = engine::physics::SphereCast(
		w.World(),
		{.origin = {0.0F, 1.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 10.0F},
		0.25F
	);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, w.Id("Near"));
	EXPECT_NEAR(hit->distance, 0.0F, kTolerance);
}

TEST(PhysicsShapeCast, TheFilterAppliesLayersAndIgnoredEntities) {
	const QueryWorld w;
	const auto enemy =
		engine::physics::SphereCast(w.World(), kAlongRow, 0.25F, {.layer_mask = LayerBit(CollisionLayer::Enemy)});
	ASSERT_TRUE(enemy.has_value());
	EXPECT_EQ(enemy->entity, w.Id("Enemy"));

	const std::array ignore{w.Id("Near"), w.Id("Far")};
	const auto past = engine::physics::CapsuleCast(w.World(), kAlongRow, 0.25F, 0.5F, {.ignore = ignore});
	ASSERT_TRUE(past.has_value());
	EXPECT_EQ(past->entity, w.Id("Enemy"));

	// The Trigger is left out by the default mask.
	const Ray at_trigger{.origin = {10.0F, 1.0F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 10.0F};
	EXPECT_FALSE(engine::physics::SphereCast(w.World(), at_trigger, 0.25F));
	EXPECT_TRUE(
		engine::physics::SphereCast(w.World(), at_trigger, 0.25F, {.layer_mask = LayerBit(CollisionLayer::Trigger)})
	);
}

TEST(PhysicsShapeCast, ACapsuleIsUprightAndItsHeightReachesOver) {
	const QueryWorld w;
	// At y = 2.4, above Near's top (y = 1.5): a capsule of radius 0.2 and height 1.0 spans y = 1.7..3.1 and passes over,
	// one of height 1.6 spans y = 1.4..3.4 and catches Near's top edge.
	const Ray high{.origin = {-4.0F, 2.4F, 0.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 6.0F};
	EXPECT_FALSE(engine::physics::CapsuleCast(w.World(), high, 0.2F, 1.0F));

	const auto hit = engine::physics::CapsuleCast(w.World(), high, 0.2F, 1.6F);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, w.Id("Near"));
	EXPECT_NEAR(hit->hit_point.x, -0.5F, kCastTolerance);
}

TEST(PhysicsShapeCast, AShapeCastHitsACharactersInnerBodyButNotAGhost) {
	const QueryWorld w;
	const auto hit = engine::physics::SphereCast(
		w.World(),
		{.origin = {-5.0F, 1.0F, 6.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 10.0F},
		0.25F
	);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, w.Id("Walker"));
	EXPECT_NEAR(hit->distance, 4.25F, kCastTolerance); // the capsule's radius is 0.5, the sphere's 0.25

	EXPECT_FALSE(
		engine::physics::SphereCast(
			w.World(),
			{.origin = {-5.0F, 1.0F, 9.0F}, .direction = {1.0F, 0.0F, 0.0F}, .max_distance = 10.0F},
			0.25F
		)
	);
}

// --- OverlapSphere / OverlapCapsule / OverlapBox ---

TEST(PhysicsOverlap, OverlapSphereReturnsEveryBodyItTouchesSortedByEntity) {
	const QueryWorld w;
	// Centered between Near and Far, 1.5 m from each and 1 m above the floor.
	EXPECT_EQ(engine::physics::OverlapSphere(w.World(), {2.0F, 1.0F, 0.0F}, 2.0F), w.Ids({"Floor", "Near", "Far"}));
}

TEST(PhysicsOverlap, AShapeTouchingNothingReturnsNothing) {
	const QueryWorld w;
	EXPECT_TRUE(engine::physics::OverlapSphere(w.World(), {2.0F, 5.0F, 0.0F}, 0.5F).empty());
	EXPECT_TRUE(engine::physics::OverlapSphere(w.World(), {2.0F, 1.0F, 0.0F}, 0.0F).empty());
	EXPECT_TRUE(engine::physics::OverlapBox(w.World(), {2.0F, 1.0F, 0.0F}, {0.0F, 1.0F, 1.0F}).empty());
}

TEST(PhysicsOverlap, TheFilterAppliesLayersAndIgnoredEntities) {
	const QueryWorld w;
	// Radius 5 around the Enemy reaches Far, the Trigger and the floor too.
	const glm::vec3 center{8.0F, 1.0F, 0.0F};
	EXPECT_EQ(
		engine::physics::OverlapSphere(w.World(), center, 5.0F, {.layer_mask = LayerBit(CollisionLayer::Enemy)}),
		w.Ids({"Enemy"})
	);
	const std::array ignore{w.Id("Floor")};
	// The Trigger is left out by the default mask.
	EXPECT_EQ(engine::physics::OverlapSphere(w.World(), center, 5.0F, {.ignore = ignore}), w.Ids({"Far", "Enemy"}));
	EXPECT_EQ(
		engine::physics::OverlapSphere(w.World(), center, 5.0F, {.layer_mask = LayerBit(CollisionLayer::Trigger)}),
		w.Ids({"Trigger"})
	);
}

TEST(PhysicsOverlap, OverlapBoxHonorsItsRotation) {
	const QueryWorld w;
	// A thin box along z from Near (z <= 0.5) to Walker's capsule (z >= 5.5), at chest height.
	const glm::vec3 center{0.0F, 1.0F, 3.0F};
	const glm::vec3 half_extents{0.2F, 0.2F, 2.8F};
	EXPECT_EQ(engine::physics::OverlapBox(w.World(), center, half_extents), w.Ids({"Near", "Walker"}));

	// Turned a quarter around y it lies along x at z = 3, clear of everything.
	const glm::quat quarter_turn = glm::angleAxis(glm::radians(90.0F), glm::vec3{0.0F, 1.0F, 0.0F});
	EXPECT_TRUE(engine::physics::OverlapBox(w.World(), center, half_extents, quarter_turn).empty());
}

TEST(PhysicsOverlap, OverlapCapsuleIsUprightAndFindsCharacterInnerBodies) {
	const QueryWorld w;
	// Above Near's top (y = 1.5): radius 0.2 and height 1.0 at y = 2.4 spans y = 1.7..3.1, height 1.6 spans 1.4..3.4.
	EXPECT_TRUE(engine::physics::OverlapCapsule(w.World(), {0.0F, 2.4F, 0.0F}, 0.2F, 1.0F).empty());
	EXPECT_EQ(engine::physics::OverlapCapsule(w.World(), {0.0F, 2.4F, 0.0F}, 0.2F, 1.6F), w.Ids({"Near"}));

	// Inside Walker's capsule, clear of the floor; Ghost has no inner body to find.
	EXPECT_EQ(engine::physics::OverlapCapsule(w.World(), {0.0F, 1.0F, 6.0F}, 0.25F, 0.5F), w.Ids({"Walker"}));
	EXPECT_TRUE(engine::physics::OverlapCapsule(w.World(), {0.0F, 1.0F, 9.0F}, 0.25F, 0.5F).empty());
}

} // namespace
