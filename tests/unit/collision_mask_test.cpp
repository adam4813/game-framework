#include <memory>
#include <string>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

using engine::physics::CharacterBody;
using engine::physics::CollisionLayer;
using engine::physics::LayerBit;
using engine::physics::RigidBody;
using engine::spatial::WorldTransform;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
// Far below any floor or resting body: a body that passed through the floor ends up here.
constexpr float kFellThrough = -5.0F;

// A world of JSON entities: a wide static floor (top face at y = 0) and whatever the test adds.
struct MaskWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	explicit MaskWorld(const std::string& floor_fields, const std::string& extra_entities) {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		const std::string level = R"({"entities": [
			{"name": "Floor", "components": {
				"rigid_body": {"motion_type": "static", )"
								  + floor_fields
								  + R"(},
				"collision_shape": {"type": "box", "box_half_extents": [20.0, 0.25, 20.0]},
				"transform": {"position": [0.0, -0.25, 0.0]}
			}})" + extra_entities + "]}";
		engine::level::LoadLevelFromSource(World(), level);
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] float Height(const char* name) const { return World().lookup(name).get<WorldTransform>().position.y; }

	void Step(const int frames) const {
		for (int i = 0; i < frames; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}
};

// A unit box at `y`, authored with the given extra rigid_body fields (layer, collision_mask).
std::string Box(const std::string& name, const float y, const std::string& fields) {
	return R"(, {"name": ")"
		   + name
		   + R"(", "components": {
		"rigid_body": {"motion_type": "dynamic")"
		   + (fields.empty() ? "" : ", " + fields)
		   + R"(},
		"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
		"transform": {"position": [0.0, )"
		   + std::to_string(y)
		   + R"(, 0.0]}
	}})";
}

std::string Walker(const std::string& fields) {
	return R"(, {"name": "Walker", "components": {
		"character_body": {)"
		   + fields
		   + R"(},
		"collision_shape": {"type": "capsule", "capsule_radius": 0.5, "capsule_height": 1.0, "offset": [0.0, 1.0, 0.0]},
		"transform": {"position": [0.0, 2.0, 0.0]}
	}})";
}

TEST(CollisionMask, DefaultsCollideWithEverything) {
	const MaskWorld w(R"("layer": "obstacle")", Box("Ball", 3.0F, R"("layer": "enemy")"));
	w.Step(180);
	EXPECT_NEAR(w.Height("Ball"), 0.5F, 0.05F);
}

TEST(CollisionMask, BodyWhoseMaskExcludesTheFloorLayerFallsThrough) {
	const MaskWorld w(R"("layer": "obstacle")", Box("Ball", 3.0F, R"("collision_mask": ["default"])"));
	w.Step(180);
	EXPECT_LT(w.Height("Ball"), kFellThrough);
}

TEST(CollisionMask, FloorWhoseMaskExcludesTheBodyLayerLetsItThroughToo) {
	const MaskWorld w(
		R"("layer": "obstacle", "collision_mask": ["default"])",
		Box("Ball", 3.0F, R"("layer": "enemy")")
	);
	w.Step(180);
	EXPECT_LT(w.Height("Ball"), kFellThrough);
}

TEST(CollisionMask, BodiesCollideWhenEachMaskIncludesTheOthersLayer) {
	const MaskWorld w(
		R"("layer": "obstacle")",
		Box("Lower", 1.0F, R"("layer": "enemy", "collision_mask": ["obstacle", "default"])")
			+ Box("Upper", 3.0F, R"("layer": "default", "collision_mask": ["obstacle", "enemy"])")
	);
	w.Step(240);
	EXPECT_NEAR(w.Height("Lower"), 0.5F, 0.05F);
	EXPECT_NEAR(w.Height("Upper"), 1.5F, 0.1F);
}

// The upper body's mask excludes the lower's layer, so they overlap; the lower one isn't held up by it either.
TEST(CollisionMask, UpperMaskExcludingLowerLayerPassesThroughAndBlocksNothing) {
	const MaskWorld w(
		R"("layer": "obstacle")",
		Box("Lower", 1.0F, R"("layer": "enemy")") + Box("Upper", 3.0F, R"("collision_mask": ["obstacle"])")
	);
	w.Step(240);
	EXPECT_NEAR(w.Height("Lower"), 0.5F, 0.05F);
	EXPECT_NEAR(w.Height("Upper"), 0.5F, 0.05F);
}

// Same pair, the other order: now the lower body's mask is the one that excludes the upper's layer.
TEST(CollisionMask, LowerMaskExcludingUpperLayerPassesThroughToo) {
	const MaskWorld w(
		R"("layer": "obstacle")",
		Box("Lower", 1.0F, R"("layer": "enemy", "collision_mask": ["obstacle"])") + Box("Upper", 3.0F, "")
	);
	w.Step(240);
	EXPECT_NEAR(w.Height("Lower"), 0.5F, 0.05F);
	EXPECT_NEAR(w.Height("Upper"), 0.5F, 0.05F);
}

TEST(CollisionMask, MaskChangedAfterCreationTakesEffect) {
	const MaskWorld w(R"("layer": "obstacle")", Box("Ball", 3.0F, R"("layer": "enemy")"));
	const auto ball = w.World().lookup("Ball");
	RigidBody body = ball.get<RigidBody>();
	body.collision_mask = LayerBit(CollisionLayer::Default);
	ball.set<RigidBody>(body);
	w.Step(180);
	EXPECT_LT(w.Height("Ball"), kFellThrough);
}

TEST(CollisionMask, CharacterLandsOnFloorByDefault) {
	const MaskWorld w(R"("layer": "obstacle")", Walker(""));
	w.Step(120);
	EXPECT_NEAR(w.Height("Walker"), 0.0F, 0.05F);
}

TEST(CollisionMask, CharacterWhoseMaskExcludesTheFloorLayerFallsThrough) {
	const MaskWorld w(R"("layer": "obstacle")", Walker(R"("collision_mask": ["default"])"));
	w.Step(180);
	EXPECT_LT(w.Height("Walker"), kFellThrough);
}

TEST(CollisionMask, FloorWhoseMaskExcludesTheCharacterLayerLetsItThrough) {
	const MaskWorld w(R"("layer": "obstacle", "collision_mask": ["default"])", Walker(""));
	w.Step(180);
	EXPECT_LT(w.Height("Walker"), kFellThrough);
}

TEST(CollisionMask, CharacterMaskIncludingTheFloorLayerStillLands) {
	const MaskWorld w(R"("layer": "obstacle")", Walker(R"("collision_mask": ["obstacle"])"));
	w.Step(120);
	EXPECT_NEAR(w.Height("Walker"), 0.0F, 0.05F);
}

// A dynamic body falling onto a character's inner body: blocked by default, passes when the character's mask excludes it.
TEST(CollisionMask, DynamicBodyPassesThroughCharacterInnerBodyWhenMasked) {
	const MaskWorld w(
		R"("layer": "obstacle")",
		Walker(R"("collision_mask": ["obstacle"])") + Box("Ball", 6.0F, R"("layer": "enemy")")
	);
	w.Step(240);
	// Fell through the standing character to the floor beside nothing: the ball rests on the floor, not on the capsule.
	EXPECT_NEAR(w.Height("Ball"), 0.5F, 0.1F);
}

TEST(CollisionMask, DynamicBodyIsHeldByCharacterInnerBodyByDefault) {
	const MaskWorld w(R"("layer": "obstacle")", Walker("") + Box("Ball", 6.0F, R"("layer": "enemy")"));
	w.Step(240);
	// The capsule is 2 m tall (origin at the feet), so a ball resting on it sits well above the floor.
	EXPECT_GT(w.Height("Ball"), 1.5F);
}

} // namespace
