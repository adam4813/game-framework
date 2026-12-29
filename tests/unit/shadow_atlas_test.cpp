#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/render/shadow_atlas.hpp"

// Which local lights get shadow maps, where in the atlas, and what each map sees: no world and no GPU.
namespace {

using namespace engine::render;

// At the origin looking down -Z, 90 degrees high, square.
View Camera() {
	return {
		.view = glm::lookAt(glm::vec3{0.0F}, glm::vec3{0.0F, 0.0F, -1.0F}, glm::vec3{0.0F, 1.0F, 0.0F}),
		.proj = glm::perspective(glm::radians(90.0F), 1.0F, kClipNear, kClipFar),
	};
}

RenderLight Spot(const flecs::entity_t id, const glm::vec3 position, const float intensity = 1.0F) {
	return {
		.kind = LightKind::Spot,
		.id = id,
		.position = position,
		.direction = {0.0F, -1.0F, 0.0F},
		.intensity = intensity,
		.range = 5.0F,
		.cone = {.inner = 20.0F, .outer = 30.0F},
		.casts_shadows = true,
	};
}

std::vector<RenderLight> Spots(const uint32_t count) {
	std::vector<RenderLight> lights;
	for (uint32_t i = 0; i < count; ++i) {
		lights.push_back(Spot(i + 1, {0.0F, 0.0F, -3.0F - static_cast<float>(i)}));
	}
	return lights;
}

std::vector<flecs::entity_t> Ids(const std::vector<RenderLight>& lights) {
	std::vector<flecs::entity_t> ids;
	for (const RenderLight& light : lights) {
		ids.push_back(light.id);
	}
	return ids;
}

using IdList = std::vector<flecs::entity_t>;

bool Overlap(const AtlasTile& a, const AtlasTile& b) {
	return a.x < b.x + b.size && b.x < a.x + a.size && a.y < b.y + b.size && b.y < a.y + a.size;
}

// Every tile of `lights` lies in the atlas and shares no texel with another; returns how many there are.
size_t ExpectApart(const ShadowAtlas& atlas, const std::vector<RenderLight>& lights, const uint32_t atlas_size) {
	std::vector<AtlasTile> all;
	for (const RenderLight& light : lights) {
		const auto tiles = atlas.TilesOf(light.id, atlas_size);
		EXPECT_FALSE(tiles.empty()) << "light " << light.id;
		all.insert(all.end(), tiles.begin(), tiles.end());
	}
	for (size_t i = 0; i < all.size(); ++i) {
		EXPECT_LE(all[i].x + all[i].size, atlas_size);
		EXPECT_LE(all[i].y + all[i].size, atlas_size);
		for (size_t j = 0; j < i; ++j) {
			EXPECT_FALSE(Overlap(all[i], all[j])) << i << " and " << j;
		}
	}
	return all.size();
}

// --- PickShadowedLights ----------------------------------------------------------------------------------------------

TEST(PickShadowedLights, TheMostImportantFirstUpToTheBudget) {
	const std::vector lights{
		Spot(1, {0.0F, 0.0F, -8.0F}),
		Spot(2, {0.0F, 0.0F, -4.0F}),
		Spot(3, {0.0F, 0.0F, -8.0F}, 10.0F), // brighter: 10 / 64 beats 1 / 16
	};
	EXPECT_EQ(Ids(PickShadowedLights(lights, Camera(), 8)), (IdList{3, 2, 1}));
	EXPECT_EQ(Ids(PickShadowedLights(lights, Camera(), 2)), (IdList{3, 2}));
	EXPECT_TRUE(PickShadowedLights(lights, Camera(), 0).empty());
}

TEST(PickShadowedLights, TiesGoToTheLowerIdWhateverTheOrder) {
	std::vector lights{Spot(7, {1.0F, 0.0F, -5.0F}), Spot(3, {-1.0F, 0.0F, -5.0F}), Spot(5, {0.0F, 1.0F, -5.0F})};
	EXPECT_EQ(Ids(PickShadowedLights(lights, Camera(), 2)), (IdList{3, 5}));
	std::ranges::reverse(lights);
	EXPECT_EQ(Ids(PickShadowedLights(lights, Camera(), 2)), (IdList{3, 5}));
}

TEST(PickShadowedLights, OnlySpotsThatCastAndWhoseRangeReachesTheView) {
	std::vector<RenderLight> lights;
	lights.push_back(Spot(1, {0.0F, 0.0F, 20.0F})); // behind the camera
	lights.push_back(Spot(2, {0.0F, 0.0F, 3.0F}));  // behind it too, but its range reaches in front
	lights.push_back(Spot(3, {0.0F, 0.0F, -5.0F}));
	lights.back().casts_shadows = false;
	lights.push_back(Spot(4, {0.0F, 0.0F, -5.0F}));
	lights.back().cone = {.inner = 0.0F, .outer = 0.0F};
	lights.push_back(Spot(5, {0.0F, 0.0F, -5.0F}));
	lights.back().kind = LightKind::Directional;
	EXPECT_EQ(Ids(PickShadowedLights(lights, Camera(), 8)), (IdList{2}));
}

// --- The tiles -------------------------------------------------------------------------------------------------------

TEST(ShadowAtlas, TileSizesFallByRankOnDesktopAndWeb) {
	const auto lights = Spots(kMaxShadowedLights);
	ShadowAtlas atlas;
	auto shapes = TileShapes(lights);
	atlas.Assign(lights, shapes);
	for (const auto& [atlas_size, first, second] : {std::array{4096U, 1024U, 512U}, {2048U, 512U, 256U}}) {
		for (size_t i = 0; i < lights.size(); ++i) {
			const auto tiles = atlas.TilesOf(lights[i].id, atlas_size);
			ASSERT_EQ(tiles.size(), 1U);
			EXPECT_EQ(tiles[0].size, i < 6 ? first : second) << "rank " << i;
		}
	}
	// 16 spots are never ranked past 24 tiles, where the smallest band begins.
	EXPECT_EQ(TileShapes(Spots(25)).back().cells, 1U);
}

TEST(ShadowAtlas, TilesNeverOverlapHoweverTheLightsComeAndGo) {
	auto lights = Spots(kMaxShadowedLights);
	ShadowAtlas atlas;
	for (uint32_t step = 0; step < 200; ++step) {
		std::ranges::rotate(lights, lights.begin() + 1 + step % 5);
		const auto count = static_cast<std::ptrdiff_t>(step * 7 % lights.size()) + 1;
		const std::vector picked(lights.begin(), lights.begin() + count);
		atlas.Assign(picked, TileShapes(picked));
		EXPECT_EQ(ExpectApart(atlas, picked, 4096), picked.size());
	}
}

// What point lights will need: six tiles each, for as many as the budget allows.
TEST(ShadowAtlas, SixTilesPerLightFitForTheWholeBudgetEvenAfterLightsWent) {
	const auto lights = Spots(kMaxShadowedLights);
	std::vector<TileShape> shapes;
	for (uint32_t i = 0; i < lights.size(); ++i) {
		shapes.push_back({.cells = i < 1 ? 4U : i < 4 ? 2U : 1U, .count = 6});
	}
	ShadowAtlas atlas;
	atlas.Assign(lights, shapes);
	EXPECT_EQ(ExpectApart(atlas, lights, 4096), 6 * lights.size());

	auto turned = lights; // every light takes another's shape
	std::ranges::rotate(turned, turned.end() - 1);
	atlas.Assign(turned, shapes);
	EXPECT_EQ(ExpectApart(atlas, turned, 4096), 6 * lights.size());
}

TEST(ShadowAtlas, ALightKeepsItsTileUntilItsBandChanges) {
	auto lights = Spots(8);
	ShadowAtlas atlas;
	atlas.Assign(lights, TileShapes(lights));
	const auto place = [&](const flecs::entity_t id) {
		const auto tiles = atlas.TilesOf(id, 4096);
		return tiles.empty() ? glm::uvec3{UINT32_MAX} : glm::uvec3{tiles[0].x, tiles[0].y, tiles[0].size};
	};
	const auto third = place(3);
	const auto eighth = place(8);

	std::swap(lights[0], lights[4]); // the same band
	atlas.Assign(lights, TileShapes(lights));
	EXPECT_EQ(place(3), third);
	EXPECT_EQ(place(8), eighth);

	lights.erase(lights.begin()); // light 7 moves up a band, light 5 goes
	atlas.Assign(lights, TileShapes(lights));
	EXPECT_EQ(place(3), third);
	EXPECT_EQ(place(8), eighth);
	EXPECT_EQ(place(7).z, 1024U);
	EXPECT_TRUE(atlas.TilesOf(5, 4096).empty());
}

// --- The Frame's tiles -----------------------------------------------------------------------------------------------

TEST(LocalShadows, FollowTheLightsByIdAsTheyGoStopCastingOrFallOutOfTheBudget) {
	RenderFrame frame;
	frame.settings.shadow_atlas_size = 4096;
	frame.settings.max_shadowed_lights = 2;
	frame.lights = Spots(3);
	ShadowAtlas atlas;
	const auto lights = [&] {
		IdList ids;
		for (const LocalShadow& shadow : LocalShadows(frame, Camera(), atlas)) {
			ids.push_back(shadow.light);
		}
		return ids;
	};
	EXPECT_EQ(lights(), (IdList{1, 2}));
	const AtlasTile second = atlas.TilesOf(2, 4096).at(0);

	frame.lights[0].casts_shadows = false;
	EXPECT_EQ(lights(), (IdList{2, 3}));
	EXPECT_EQ(atlas.TilesOf(2, 4096).at(0).x, second.x) << "it keeps its tile";

	frame.lights[2].intensity = 100.0F;
	frame.settings.max_shadowed_lights = 1;
	EXPECT_EQ(lights(), (IdList{3}));

	frame.lights.clear();
	EXPECT_TRUE(lights().empty());
	EXPECT_TRUE(atlas.TilesOf(3, 4096).empty());
}

TEST(SpotShadowView, HoldsTheConeWithABorderForTheFilterWhereverItPoints) {
	for (const glm::vec3 direction :
		 {glm::vec3{0.0F, -1.0F, 0.0F}, {0.0F, 1.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.3F, -0.9F, 0.2F}}) {
		for (const float outer : {0.5F, 30.0F, 80.0F}) {
			for (const uint32_t size : {64U, 1024U}) {
				RenderLight light = Spot(1, {4.0F, 5.0F, -6.0F});
				light.direction = glm::normalize(direction);
				light.cone = {.inner = 0.0F, .outer = outer};
				const ShadowView view = SpotShadowView(light, size);
				const glm::vec3 side = glm::normalize(glm::cross(light.direction, glm::vec3{0.1F, 0.2F, 0.97F}));
				const glm::vec3 other = glm::cross(light.direction, side);
				const float angle = glm::radians(outer);
				const float texel = 2.0F / static_cast<float>(size); // in clip space
				for (int i = 0; i < 16; ++i) {
					const float turn = glm::radians(22.5F * static_cast<float>(i));
					const glm::vec3 out = side * std::cos(turn) + other * std::sin(turn);
					const glm::vec3 ray = light.direction * std::cos(angle) + out * std::sin(angle);
					const glm::vec4 clip = view.view_proj * glm::vec4(light.position + ray * 4.99F, 1.0F);
					EXPECT_LE(std::max(std::abs(clip.x), std::abs(clip.y)) / clip.w, 1.0F - 4.9F * texel);
					EXPECT_GE(clip.z, 0.0F);
					EXPECT_TRUE(view.frustum.ContainsSphere(light.position + ray * 4.99F, 0.0F));
				}
				const auto depth_at = [&](const float distance) {
					const glm::vec4 clip =
						view.view_proj * glm::vec4(light.position + light.direction * distance, 1.0F);
					return clip.z / clip.w;
				};
				EXPECT_NEAR(depth_at(kLightNear), 1.0F, 0.001F);
				EXPECT_GT(depth_at(1.0F), depth_at(2.0F)) << "nearer is greater";
				EXPECT_FALSE(view.frustum.ContainsSphere(light.position - light.direction, 0.5F));
				EXPECT_FALSE(view.frustum.ContainsSphere(light.position + light.direction * 7.0F, 1.0F));
			}
		}
	}
}

} // namespace
