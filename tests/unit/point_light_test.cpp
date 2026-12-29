#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

#include "engine/engine.hpp"
#include "engine/render/light_clusters.hpp"
#include "engine_world.hpp"

using engine::render::EffectiveCone;
using engine::render::EffectiveRange;
using engine::render::LightKind;
using engine::render::PointLight;
using engine::render::RenderLight;
using engine::render::SpotLight;
using engine::spatial::Transform;

// ── Range ───────────────────────────────────────────────────────────────────────────────────────

TEST(PointLightRange, AnAuthoredRangeIsUsedAsIs) { EXPECT_FLOAT_EQ(EffectiveRange({.range = 6.5F}), 6.5F); }

TEST(PointLightRange, AnUnsetRangeIsWhereTheLightFallsToOne256th) {
	// 1 / (1 + d^2) * 4 = 1/256 at d^2 = 1023.
	EXPECT_NEAR(
		EffectiveRange({.intensity = 4.0F, .constant = 1.0F, .linear = 0.0F, .quadratic = 1.0F}),
		31.984F,
		0.01F
	);
	// 1 / (1 + d) = 1/256 at d = 255.
	EXPECT_NEAR(EffectiveRange({.constant = 1.0F, .linear = 1.0F, .quadratic = 0.0F}), 255.0F, 0.01F);
}

TEST(PointLightRange, ShadowsReachAtLeastAsFarAsTheLight) {
	for (float intensity = 0.005F; intensity < 100'000.0F; intensity *= 1.1F) {
		const float range = EffectiveRange({.intensity = intensity});
		const float reach = engine::render::ShadowRange({.intensity = intensity});
		EXPECT_GE(reach, range) << "intensity " << intensity;
		EXPECT_LE(reach, 2.0F * range) << "intensity " << intensity;
	}
	EXPECT_FLOAT_EQ(engine::render::ShadowRange({.range = 6.5F}), 6.5F);
	EXPECT_FLOAT_EQ(engine::render::ShadowRange({.intensity = 0.0F}), 0.0F);
}

TEST(PointLightRange, ADefaultLightDerivesARangePastItsVisibleFade) { EXPECT_NEAR(EffectiveRange({}), 87.9F, 0.1F); }

TEST(PointLightRange, ALightThatNeverFadesIsCapped) {
	EXPECT_FLOAT_EQ(EffectiveRange({.constant = 1.0F, .linear = 0.0F, .quadratic = 0.0F}), 1000.0F);
	EXPECT_FLOAT_EQ(EffectiveRange({.constant = 1.0F, .linear = 0.001F, .quadratic = 0.0F}), 1000.0F);
}

TEST(PointLightRange, ALightTooDimToSeeHasNoRange) {
	EXPECT_FLOAT_EQ(EffectiveRange({.intensity = 0.0F}), 0.0F);
	EXPECT_FLOAT_EQ(EffectiveRange({.intensity = 0.001F}), 0.0F);
}

// ── Cone ────────────────────────────────────────────────────────────────────────────────────────

TEST(SpotLightCone, AnglesOutOfRangeAreHeldToOneThatCanBeDrawn) {
	constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
	struct Case {
		float inner, outer, drawn_inner, drawn_outer;
	};
	for (const Case c : {
			 Case{15, 40, 15, 40},
			 Case{50, 40, 40, 40}, // inner past outer: a hard edge
			 Case{15, 90, 15, 80},
			 Case{170, 180, 80, 80},
			 Case{0, 0, 0, 0},
			 Case{-10, 30, 0, 30},
			 Case{-10, -5, 0, 0},
			 Case{kNaN, 30, 0, 30},
			 Case{15, kNaN, 0, 0},
		 }) {
		const auto cone = EffectiveCone({.inner_angle = c.inner, .outer_angle = c.outer});
		EXPECT_FLOAT_EQ(cone.inner, c.drawn_inner) << c.inner << ", " << c.outer;
		EXPECT_FLOAT_EQ(cone.outer, c.drawn_outer) << c.inner << ", " << c.outer;
		const auto fade = engine::render::ConeFadeOf(cone);
		EXPECT_TRUE(std::isfinite(fade.scale) && std::isfinite(fade.offset)) << c.inner << ", " << c.outer;
	}
}

// ── Into the Frame ──────────────────────────────────────────────────────────────────────────────

namespace {

// A headless world with a camera at z = 10.
struct LightWorld : test_support::EngineWorld {
	LightWorld() {
		World()
			.entity("Camera")
			.set<engine::spatial::Transform>({.position = {0, 0, 10}})
			.set<engine::render::Camera>({});
	}

	void AddLights(const int count) const {
		for (int i = 0; i < count; ++i) {
			World().entity().set<engine::spatial::Transform>({}).set<PointLight>({});
		}
	}

	[[nodiscard]] const std::vector<RenderLight>& Lights() const {
		return World().get<engine::render::RenderFrame>().lights;
	}
};

} // namespace

TEST(PointLightFrame, EveryLightInTheSceneReachesTheFrame) {
	LightWorld world;
	world.AddLights(1000);
	world.Step();
	EXPECT_EQ(std::ranges::count(world.Lights(), LightKind::Point, &RenderLight::kind), 1000);
}

TEST(PointLightFrame, ALightCarriesItsFieldsItsWorldPositionAndItsRange) {
	LightWorld world;
	const auto entity = world.World()
							.entity("Lamp")
							.set<engine::spatial::Transform>({.position = {1, 2, 3}})
							.set<PointLight>(
								{.color = {.r = 10, .g = 20, .b = 30, .a = 255},
								 .intensity = 2.0F,
								 .constant = 1.0F,
								 .linear = 0.5F,
								 .quadratic = 0.25F,
								 .range = 8.0F,
								 .casts_shadows = true}
							);
	world.Step();
	const auto lamp = std::ranges::find(world.Lights(), entity.id(), &RenderLight::id);
	ASSERT_NE(lamp, world.Lights().end());
	EXPECT_EQ(lamp->kind, LightKind::Point);
	EXPECT_EQ(lamp->position, glm::vec3(1, 2, 3));
	EXPECT_EQ(lamp->color.g, 20);
	EXPECT_FLOAT_EQ(lamp->intensity, 2.0F);
	EXPECT_EQ(lamp->attenuation, glm::vec3(1.0F, 0.5F, 0.25F));
	EXPECT_FLOAT_EQ(lamp->range, 8.0F);
	EXPECT_TRUE(lamp->casts_shadows);
	EXPECT_FALSE(PointLight{}.casts_shadows) << "off unless asked for";
}

TEST(PointLightFrame, AnUnsetRangeArrivesDerived) {
	LightWorld world;
	const auto entity = world.World().entity().set<engine::spatial::Transform>({}).set<PointLight>({});
	world.Step();
	const auto lamp = std::ranges::find(world.Lights(), entity.id(), &RenderLight::id);
	ASSERT_NE(lamp, world.Lights().end());
	EXPECT_FLOAT_EQ(lamp->range, EffectiveRange(PointLight{}));
}

namespace {

constexpr float kQuarterTurn = std::numbers::pi_v<float> / 2.0F;

// The one spot light in the Frame `world` extracts next.
RenderLight SpotIn(LightWorld& world) {
	world.Step();
	const auto spot = std::ranges::find(world.Lights(), LightKind::Spot, &RenderLight::kind);
	if (spot == world.Lights().end()) {
		ADD_FAILURE() << "no spot light in the Frame";
		return {};
	}
	return *spot;
}

void ExpectDirection(const RenderLight& light, const glm::vec3 expected) {
	EXPECT_LT(glm::length(light.direction - expected), 1e-5F)
		<< light.direction.x
		<< ", "
		<< light.direction.y
		<< ", "
		<< light.direction.z;
}

} // namespace

TEST(SpotLightFrame, ALightCarriesAPointLightsFieldsAndItsCone) {
	LightWorld world;
	world.World()
		.entity()
		.set<Transform>({.position = {1, 2, 3}})
		.set<SpotLight>(
			{.intensity = 2.0F,
			 .linear = 0.5F,
			 .range = 8.0F,
			 .inner_angle = 12.0F,
			 .outer_angle = 95.0F,
			 .casts_shadows = true}
		);
	const RenderLight light = SpotIn(world);
	EXPECT_EQ(light.position, glm::vec3(1, 2, 3));
	EXPECT_FLOAT_EQ(light.intensity, 2.0F);
	EXPECT_FLOAT_EQ(light.attenuation.y, 0.5F);
	EXPECT_FLOAT_EQ(light.range, 8.0F);
	EXPECT_FLOAT_EQ(light.cone.inner, 12.0F);
	EXPECT_FLOAT_EQ(light.cone.outer, 80.0F);
	EXPECT_TRUE(light.casts_shadows);
	ExpectDirection(light, {0, 0, -1});
}

TEST(SpotLightFrame, ItsParentTurnsItWhateverTheScale) {
	LightWorld world;
	// The parent turns left, so the light, facing the parent's -Z, shines down the world's -X.
	const auto parent =
		world.World().entity().set<Transform>({.rotation = {0, kQuarterTurn, 0}, .scale = {3, 0.5F, 7}});
	const auto light = world.World().entity().child_of(parent).set<Transform>({}).set<SpotLight>({});
	ExpectDirection(SpotIn(world), {-1, 0, 0});

	parent.set<Transform>({.scale = {1, 1, -2}}); // mirrored: the parent's -Z is the world's +Z
	ExpectDirection(SpotIn(world), {0, 0, 1});

	parent.set<Transform>({});
	light.set<Transform>({.rotation = {-kQuarterTurn, 0, 0}});
	ExpectDirection(SpotIn(world), {0, -1, 0});

	light.set<Transform>({.rotation = {-kQuarterTurn, 0, 0}, .scale = glm::vec3(0.0F)});
	EXPECT_NEAR(glm::length(SpotIn(world).direction), 1.0F, 1e-5F) << "a scale of zero";
}

TEST(SpotLightFrame, ALookAtTargetAimsIt) {
	LightWorld world;
	const auto target = world.World().entity().set<Transform>({.position = {5, 2, 3}});
	world.World()
		.entity()
		.set<Transform>({.position = {1, 2, 3}})
		.set<SpotLight>({})
		.add<engine::render::LookAt>(target);
	ExpectDirection(SpotIn(world), {1, 0, 0});

	target.set<Transform>({.position = {1, 2, 3}}); // at the light itself: its own forward again
	ExpectDirection(SpotIn(world), {0, 0, -1});
}

// The importance order the Renderer keeps lights in, over a real Frame's lights: a still view gives the same order
// Frame after Frame.
TEST(PointLightFrame, AStillViewKeepsItsLightsInOneOrder) {
	LightWorld world;
	world.AddLights(20); // all at the origin, so every one ties and the id decides
	world.Step();
	std::vector<uint32_t> first;
	engine::render::SortLightsByImportance(world.Lights(), {0, 0, 10}, first);
	world.Step();
	std::vector<uint32_t> second;
	engine::render::SortLightsByImportance(world.Lights(), {0, 0, 10}, second);
	ASSERT_EQ(first.size(), 20U);
	for (size_t i = 0; i < first.size(); ++i) {
		EXPECT_EQ(world.Lights()[first[i]].id, world.Lights()[second[i]].id);
	}
	for (size_t i = 1; i < first.size(); ++i) {
		EXPECT_LT(world.Lights()[first[i - 1]].id, world.Lights()[first[i]].id);
	}
}
