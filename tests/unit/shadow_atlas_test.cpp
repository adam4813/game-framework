#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/render/render_passes.hpp"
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

RenderLight Point(const flecs::entity_t id, const glm::vec3 position) {
	RenderLight light = Spot(id, position);
	light.kind = LightKind::Point;
	return light;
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
		const auto tiles = atlas.TilesOf(light.Key(), atlas_size);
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
			const auto tiles = atlas.TilesOf(lights[i].Key(), atlas_size);
			ASSERT_EQ(tiles.size(), 1U);
			EXPECT_EQ(tiles[0].size, i < 6 ? first : second) << "rank " << i;
		}
	}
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

TEST(ShadowAtlas, SixTilesPerPointLightFitForTheWholeBudgetEvenAfterLightsWent) {
	auto lights = Spots(kMaxShadowedLights);
	for (RenderLight& light : lights) {
		light.kind = LightKind::Point;
	}
	const std::vector<TileShape> shapes = TileShapes(lights);
	for (size_t i = 0; i < lights.size(); ++i) {
		EXPECT_EQ(shapes[i], (TileShape{.cells = i < 1 ? 4U : i < 4 ? 2U : 1U, .count = 6})) << "rank " << i;
	}
	ShadowAtlas atlas;
	atlas.Assign(lights, shapes);
	EXPECT_EQ(ExpectApart(atlas, lights, 4096), 6 * lights.size());

	auto turned = lights; // every light takes another's shape
	std::ranges::rotate(turned, turned.end() - 1);
	atlas.Assign(turned, shapes);
	EXPECT_EQ(ExpectApart(atlas, turned, 4096), 6 * lights.size());
}

// Every mix of spots and points, coming, going and changing rank, up to the whole budget.
TEST(ShadowAtlas, SpotsAndPointsShareTheAtlasAsBandsChange) {
	std::vector<RenderLight> lights;
	for (uint32_t i = 0; i < 2 * kMaxShadowedLights; ++i) {
		const glm::vec3 position{0.0F, 0.0F, -3.0F};
		lights.push_back(i % 3 == 0 ? Spot(i + 1, position) : Point(i + 1, position));
	}
	ShadowAtlas atlas;
	for (uint32_t step = 0; step < 300; ++step) {
		std::ranges::rotate(lights, lights.begin() + 1 + step % 7);
		std::swap(lights[step % 5], lights[5 + step % 11]);
		const auto count = static_cast<std::ptrdiff_t>(step * 5 % kMaxShadowedLights) + 1;
		const std::vector picked(lights.begin(), lights.begin() + count);
		atlas.Assign(picked, TileShapes(picked));
		const auto points = static_cast<size_t>(std::ranges::count(picked, LightKind::Point, &RenderLight::kind));
		EXPECT_EQ(ExpectApart(atlas, picked, 4096), picked.size() + 5 * points);
	}
}

// The next in rank gets smaller tiles once a point light took six.
TEST(ShadowAtlas, BandsCountTilesNotLights) {
	const std::vector lights{Spot(1, {}), Point(2, {}), Spot(3, {}), Point(4, {}), Point(5, {}), Point(6, {})};
	const auto shapes = TileShapes(lights);
	std::vector<uint32_t> cells;
	for (const TileShape& shape : shapes) {
		cells.push_back(shape.cells);
	}
	EXPECT_EQ(cells, (std::vector<uint32_t>{4, 2, 2, 2, 2, 1}));
}

TEST(ShadowAtlas, ALightKeepsItsTileUntilItsBandChanges) {
	auto lights = Spots(8);
	ShadowAtlas atlas;
	atlas.Assign(lights, TileShapes(lights));
	const auto place = [&](const flecs::entity_t id) {
		const auto tiles = atlas.TilesOf({id, LightKind::Spot}, 4096);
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
	EXPECT_TRUE(atlas.TilesOf({5, LightKind::Spot}, 4096).empty());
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
			ids.push_back(shadow.light.id);
		}
		return ids;
	};
	EXPECT_EQ(lights(), (IdList{1, 2}));
	const AtlasTile second = atlas.TilesOf({2, LightKind::Spot}, 4096).at(0);

	frame.lights[0].casts_shadows = false;
	EXPECT_EQ(lights(), (IdList{2, 3}));
	EXPECT_EQ(atlas.TilesOf({2, LightKind::Spot}, 4096).at(0).x, second.x) << "it keeps its tile";

	frame.lights[2].intensity = 100.0F;
	frame.settings.max_shadowed_lights = 1;
	EXPECT_EQ(lights(), (IdList{3}));

	frame.lights.clear();
	EXPECT_TRUE(lights().empty());
	EXPECT_TRUE(atlas.TilesOf({3, LightKind::Spot}, 4096).empty());
}

TEST(LocalShadows, APointLightHasSixTilesAndCountsOnce) {
	RenderFrame frame;
	frame.settings.shadow_atlas_size = 4096;
	frame.settings.max_shadowed_lights = 2;
	frame.lights = {Point(1, {0.0F, 0.0F, -3.0F}), Point(2, {0.0F, 0.0F, -4.0F}), Point(3, {0.0F, 0.0F, -5.0F})};
	ShadowAtlas atlas;
	const auto shadows = LocalShadows(frame, Camera(), atlas);
	ASSERT_EQ(shadows.size(), 2 * kCubeFaces);
	for (uint32_t i = 0; i < shadows.size(); ++i) {
		EXPECT_EQ(shadows[i].light.id, 1 + i / kCubeFaces) << "a light's tiles follow each other";
	}
	ExpectApart(atlas, {frame.lights[0], frame.lights[1]}, 4096);
	frame.lights[0].casts_shadows = false;
	frame.lights[1].range = 0.0F;
	EXPECT_EQ(LocalShadows(frame, Camera(), atlas).size(), kCubeFaces);
}

// One entity's PointLight and SpotLight share its id. Whichever comes first in the Frame, they rank the same.
TEST(LocalShadows, APointAndASpotLightOnOneEntityHaveTheirOwnTiles) {
	RenderFrame frame;
	frame.settings.shadow_atlas_size = 4096;
	frame.lights = {Point(1, {0.0F, 0.0F, -3.0F}), Spot(1, {0.0F, 0.0F, -3.0F})};
	ShadowAtlas atlas;
	const auto shadows = LocalShadows(frame, Camera(), atlas);
	ASSERT_EQ(shadows.size(), kCubeFaces + 1);
	for (size_t i = 0; i < shadows.size(); ++i) {
		for (size_t j = 0; j < i; ++j) {
			EXPECT_FALSE(Overlap(shadows[i].tile, shadows[j].tile)) << i << " and " << j;
		}
	}
	std::ranges::reverse(frame.lights);
	const auto again = LocalShadows(frame, Camera(), atlas);
	ASSERT_EQ(again.size(), shadows.size());
	for (size_t i = 0; i < shadows.size(); ++i) {
		EXPECT_EQ(again[i].tile, shadows[i].tile) << i;
	}
}

// What a lookup at `at` (relative to the light) reaches: the point moved by the normal offset, then the filter.
TEST(PointShadowView, AFaceHoldsItsQuarterAndWhatALookupAtItsEdgeReaches) {
	constexpr float kReach = 3.0F;   // texels, shadows.wgsl's kFilterReach
	constexpr float kOffset = 1.75F; // shadows.wgsl's kTileNormalOffset
	const RenderLight light = Point(1, {4.0F, 5.0F, -6.0F});
	for (const uint32_t size : {64U, 1024U}) {
		for (uint32_t face = 0; face < kCubeFaces; ++face) {
			const ShadowView view = PointShadowView(light, face, size);
			const uint32_t main = face / 2;
			for (const glm::vec2 side :
				 {glm::vec2{1, 1}, {1, -1}, {-1, 1}, {-1, -1}, {1, 0}, {0, 1}, {-1, 0}, {0, 0}}) {
				glm::vec3 at{};
				at[static_cast<int>(main)] = face % 2 == 0 ? 2.0F : -2.0F;
				at[static_cast<int>((main + 1) % 3)] = 2.0F * side.x;
				at[static_cast<int>((main + 2) % 3)] = 2.0F * side.y;
				for (int n = 0; n < 200; ++n) { // normals all around
					const float height = 1.0F - (2.0F * static_cast<float>(n) + 1.0F) / 200.0F;
					const float turn = 2.399963F * static_cast<float>(n);
					const float out = std::sqrt(1.0F - height * height);
					const glm::vec3 normal{out * std::cos(turn), height, out * std::sin(turn)};
					if (glm::dot(normal, at) > 0.0F) continue; // faces away: unlit
					glm::vec3 axis{};
					axis[static_cast<int>(main)] = face % 2 == 0 ? 1.0F : -1.0F;
					const float offset = kOffset * glm::length(glm::cross(normal, axis)) * view.texel * 2.0F;
					const glm::vec4 clip = view.view_proj * glm::vec4(light.position + at + normal * offset, 1.0F);
					ASSERT_GT(clip.w, 0.0F);
					const float edge = std::max(std::abs(clip.x), std::abs(clip.y)) / clip.w;
					EXPECT_LE(edge + kReach * 2.0F / static_cast<float>(size), 1.0F) << "face " << face;
				}
			}
		}
	}
}

// Six faces culled together keep what each alone does, and the range keeps out the rest.
TEST(PointShadowView, CullingTheSixFacesTogetherMatchesOneByOne) {
	RenderFrame frame;
	const RenderLight light = Point(1, {1.0F, 2.0F, 3.0F}); // reaches 5 m
	for (int i = 0; i < 5000; ++i) {                        // enough for threads
		const glm::vec3 cell{i % 17, i / 17 % 17, i / 289};
		frame.draws.push_back({
			.bounds = {.center = light.position + cell - 8.0F, .radius = 0.3F},
			.flags = i % 5 == 0 ? 0U : draw_flags::kCastsShadow,
		});
	}
	std::vector<ShadowView> views{SpotShadowView(Spot(2, {}), 256)};
	for (uint32_t face = 0; face < kCubeFaces; ++face) {
		views.push_back(PointShadowView(light, face, 256));
	}
	views.push_back(SpotShadowView(Spot(3, {}), 256));
	std::vector<std::vector<uint32_t>> casters;
	CollectCasters(frame, views, casters);
	ASSERT_EQ(casters.size(), views.size());
	for (size_t v = 0; v < views.size(); ++v) {
		std::vector<uint32_t> expected;
		for (uint32_t i = 0; i < frame.draws.size(); ++i) {
			const DrawBounds& bounds = frame.draws[i].bounds;
			const float radius = bounds.radius * kCullMargin;
			const DrawBounds& reach = views[v].reach;
			if (i % 5 == 0 || !views[v].frustum.ContainsSphere(bounds.center, radius)) continue;
			if (reach.radius > 0.0F && glm::distance(bounds.center, reach.center) > reach.radius + radius) continue;
			expected.push_back(i);
		}
		EXPECT_EQ(casters[v], expected) << "view " << v;
		EXPECT_FALSE(casters[v].empty()) << "view " << v;
	}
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
