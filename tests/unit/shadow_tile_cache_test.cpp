#include <gtest/gtest.h>

#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/render/render_passes.hpp"
#include "engine/render/shadow_tile_cache.hpp"
#include "engine_world.hpp"

// Which tiles are drawn again, over a hand-built Frame's lights, atlas and casters: no GPU.
namespace {

using namespace engine::render;

using Tiles = std::vector<uint32_t>;

// A light's id in a Frame's shadows, and which of its tiles.
constexpr flecs::entity_t kSpot = 101;
constexpr flecs::entity_t kPoint = 102;
// The tiles of Lights()'s shadows: the spot light's, then the point light's faces.
constexpr uint32_t kSpotTile = 0;
constexpr uint32_t kRight = 1; // +X
constexpr uint32_t kLeft = 2;  // -X
const Tiles kAll{0, 1, 2, 3, 4, 5, 6};

RenderLight Light(const LightKind kind, const flecs::entity_t id, const glm::vec3 position) {
	return {
		.kind = kind,
		.id = id,
		.position = position,
		.direction = {0.0F, -1.0F, 0.0F},
		.range = 5.0F,
		.cone = {.inner = 20.0F, .outer = 30.0F},
		.casts_shadows = true,
	};
}

struct Shadows {
	RenderFrame frame;
	View camera{
		.view = glm::lookAt(glm::vec3{0.0F, 0.0F, 30.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F}),
		.proj = glm::perspective(glm::radians(90.0F), 1.0F, kClipNear, kClipFar),
	};
	ShadowAtlas atlas;
	DrawTracker tracker;
	ShadowTileCache cache;

	// A spot light shining down from (-10, 0, 0), and a point light at (10, 0, 0) that is less important.
	Shadows() {
		frame.lights = {Light(LightKind::Spot, kSpot, {-10, 0, 0}), Light(LightKind::Point, kPoint, {10, 0, 0})};
		frame.lights[0].intensity = 10.0F;
		frame.materials = {{}};
	}

	void Put(const flecs::entity_t entity, const glm::vec3 position) {
		std::erase_if(frame.draws, [&](const DrawItem& item) { return item.entity == entity; });
		frame.draws.push_back({
			.shape = DrawShape::Cube,
			.transform = glm::translate(glm::mat4{1.0F}, position),
			.bounds = {.center = position, .radius = 0.2F},
			.flags = draw_flags::kCastsShadow,
			.entity = entity,
		});
	}

	// The Frame's tiles that need drawing, all of which are then drawn.
	Tiles Draw() {
		const auto shadows = LocalShadows(frame, camera, atlas);
		const Tiles stale = cache.Stale(shadows, frame, tracker.Diff(frame, [](flecs::entity_t) { return false; }));
		for (const uint32_t tile : stale) {
			cache.Drawn(shadows[tile]);
		}
		return stale;
	}
};

TEST(ShadowTileCache, AStillSceneIsDrawnOnce) {
	Shadows s;
	s.Put(1, {-10, -2, 0});
	EXPECT_EQ(s.Draw(), kAll);
	EXPECT_EQ(s.Draw(), Tiles{});
}

// It's drawn again where the caster was and where it is.
TEST(ShadowTileCache, ACasterThatMovesRedrawsTheTilesItLeavesAndEnters) {
	Shadows s;
	s.Put(1, {0, 0, 0});
	s.Draw();
	s.Put(1, {-10, -2, 0});
	EXPECT_EQ(s.Draw(), Tiles{kSpotTile});
	s.Put(1, {-10, -2.1F, 0});
	EXPECT_EQ(s.Draw(), Tiles{kSpotTile});
	s.Put(1, {12, 0, 0});
	EXPECT_EQ(s.Draw(), (Tiles{kSpotTile, kRight}));
	s.Put(1, {8, 0, 0});
	EXPECT_EQ(s.Draw(), (Tiles{kRight, kLeft}));
	s.Put(1, {0, 0, 0});
	EXPECT_EQ(s.Draw(), Tiles{kLeft});
	s.Put(1, {0, 1, 0});
	EXPECT_EQ(s.Draw(), Tiles{});
}

TEST(ShadowTileCache, ACasterThatComesOrGoesRedrawsOnlyItsTiles) {
	Shadows s;
	s.Draw();
	s.Put(1, {12, 0, 0});
	EXPECT_EQ(s.Draw(), Tiles{kRight});
	s.frame.draws.clear();
	EXPECT_EQ(s.Draw(), Tiles{kRight});
}

TEST(ShadowTileCache, OnlyWhatShapesALightsMapsRedrawsThem) {
	Shadows s;
	s.Draw();
	s.frame.lights[0].direction = glm::normalize(glm::vec3{0.1F, -1.0F, 0.0F});
	EXPECT_EQ(s.Draw(), Tiles{kSpotTile});
	s.frame.lights[0].cone.outer = 31.0F;
	EXPECT_EQ(s.Draw(), Tiles{kSpotTile});
	s.frame.lights[1].range = 5.5F;
	EXPECT_EQ(s.Draw(), (Tiles{1, 2, 3, 4, 5, 6}));
	s.frame.lights[1].position.y = 0.1F;
	EXPECT_EQ(s.Draw(), (Tiles{1, 2, 3, 4, 5, 6}));
	s.frame.lights[0].intensity = 11.0F; // a flicker
	s.frame.lights[1].color = {.r = 255, .g = 0, .b = 0, .a = 255};
	EXPECT_EQ(s.Draw(), Tiles{});
}

// A light with no authored range gets one from its intensity, so its maps have to outlast small changes to it.
TEST(ShadowTileCache, AFlickeringLampWithNoAuthoredRangeKeepsItsTiles) {
	test_support::EngineWorld w;
	w.World().entity("Camera").set<engine::spatial::Transform>({.position = {0.0F, 2.0F, 8.0F}}).set<Camera>({});
	const auto lamp =
		w.World().entity("Lamp").set<engine::spatial::Transform>({}).set<PointLight>({.casts_shadows = true});
	ShadowAtlas atlas;
	DrawTracker tracker;
	ShadowTileCache cache;
	const auto draw = [&] {
		w.Step();
		const auto& frame = w.World().get<RenderFrame>();
		const auto shadows = LocalShadows(frame, frame.views.front(), atlas);
		const Tiles stale = cache.Stale(shadows, frame, tracker.Diff(frame, [](flecs::entity_t) { return false; }));
		for (const uint32_t tile : stale) {
			cache.Drawn(shadows[tile]);
		}
		return stale.size();
	};
	EXPECT_EQ(draw(), kCubeFaces);
	for (const float intensity : {1.2F, 0.8F, 1.1F, 0.95F}) {
		lamp.get_mut<PointLight>().intensity = intensity;
		EXPECT_EQ(draw(), 0U) << "intensity " << intensity;
	}
}

TEST(ShadowTileCache, AnotherPlaceOrSizeInTheAtlasRedraws) {
	Shadows s;
	s.Draw();
	s.frame.lights[0].intensity = 0.001F; // now the point light comes first and takes the larger tiles
	EXPECT_EQ(s.Draw(), kAll);
	EXPECT_EQ(s.Draw(), Tiles{});
	s.frame.settings.shadow_atlas_size = 2 * s.frame.settings.shadow_atlas_size;
	EXPECT_EQ(s.Draw(), kAll);
}

// Meanwhile, its casters may have moved with nobody looking.
TEST(ShadowTileCache, ALightThatWasOutOfViewOrOverTheBudgetStartsOver) {
	Shadows s;
	s.Draw();
	const std::vector<RenderLight> both = s.frame.lights;
	s.frame.lights.pop_back();
	EXPECT_EQ(s.Draw(), Tiles{});
	s.frame.lights = both;
	EXPECT_EQ(s.Draw(), (Tiles{1, 2, 3, 4, 5, 6}));

	s.frame.settings.max_shadowed_lights = 1;
	EXPECT_EQ(s.Draw(), Tiles{});
	s.frame.settings.max_shadowed_lights = 8;
	EXPECT_EQ(s.Draw(), (Tiles{1, 2, 3, 4, 5, 6}));
}

TEST(ShadowTileCache, ATileNotFullyDrawnIsDrawnAgain) {
	Shadows s;
	const auto shadows = LocalShadows(s.frame, s.camera, s.atlas);
	const auto stale = [&] {
		return s.cache.Stale(shadows, s.frame, s.tracker.Diff(s.frame, [](flecs::entity_t) { return false; }));
	};
	EXPECT_EQ(stale(), kAll);
	s.cache.Drawn(shadows[3]);
	EXPECT_EQ(stale(), (Tiles{0, 1, 2, 4, 5, 6}));
}

TEST(ShadowTileCache, InvalidateAllAndANewRenderersFirstFrameDrawEveryTile) {
	Shadows s;
	s.Put(1, {-10, -2, 0});
	s.Draw();
	s.tracker.InvalidateAll();
	EXPECT_EQ(s.Draw(), kAll);
	s.cache.Clear();
	EXPECT_EQ(s.Draw(), kAll);
	// After a device loss.
	s.tracker = {};
	s.cache = {};
	EXPECT_EQ(s.Draw(), kAll);
}

} // namespace
