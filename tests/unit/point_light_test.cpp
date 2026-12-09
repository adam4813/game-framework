#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

#include "engine/engine.hpp"
#include "engine/render/light_clusters.hpp"
#include "engine_world.hpp"

using engine::render::EffectiveRange;
using engine::render::LightKind;
using engine::render::PointLight;
using engine::render::RenderLight;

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

TEST(PointLightRange, ADefaultLightDerivesARangePastItsVisibleFade) { EXPECT_NEAR(EffectiveRange({}), 87.9F, 0.1F); }

TEST(PointLightRange, ALightThatNeverFadesIsCapped) {
	EXPECT_FLOAT_EQ(EffectiveRange({.constant = 1.0F, .linear = 0.0F, .quadratic = 0.0F}), 1000.0F);
	EXPECT_FLOAT_EQ(EffectiveRange({.constant = 1.0F, .linear = 0.001F, .quadratic = 0.0F}), 1000.0F);
}

TEST(PointLightRange, ALightTooDimToSeeHasNoRange) {
	EXPECT_FLOAT_EQ(EffectiveRange({.intensity = 0.0F}), 0.0F);
	EXPECT_FLOAT_EQ(EffectiveRange({.intensity = 0.001F}), 0.0F);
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
								 .range = 8.0F}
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
}

TEST(PointLightFrame, AnUnsetRangeArrivesDerived) {
	LightWorld world;
	const auto entity = world.World().entity().set<engine::spatial::Transform>({}).set<PointLight>({});
	world.Step();
	const auto lamp = std::ranges::find(world.Lights(), entity.id(), &RenderLight::id);
	ASSERT_NE(lamp, world.Lights().end());
	EXPECT_FLOAT_EQ(lamp->range, EffectiveRange(PointLight{}));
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
