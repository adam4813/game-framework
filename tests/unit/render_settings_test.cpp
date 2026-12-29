// RenderSettings: the game's render quality in one reflected singleton, read from its config/render.json at start-up,
// set in code, and copied into the RenderFrame each Frame.

#include <gtest/gtest.h>

#include <nlohmann/json.hpp>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "temp_directory.hpp"

using engine::render::ParseRenderSettings;
using engine::render::RenderFrame;
using engine::render::RenderSettings;

namespace {

TEST(RenderSettings, MsaaDefaultsToFourSamples) {
	test_support::EngineWorld w;
	EXPECT_EQ(w.World().get<RenderSettings>().msaa_samples, 4);
	w.Step();
	EXPECT_EQ(w.World().get<RenderFrame>().settings.msaa_samples, 4U);
}

TEST(RenderSettings, AChangeInCodeReachesTheNextFrame) {
	test_support::EngineWorld w;
	w.World().set<RenderSettings>({.msaa_samples = 1});
	w.Step();
	EXPECT_EQ(w.World().get<RenderFrame>().settings.msaa_samples, 1U);
}

// The Renderer letterboxes the Canvas into the window, so the Frame says how large the Canvas is.
TEST(RenderSettings, TheFrameCarriesTheCanvasSize) {
	test_support::EngineWorld w;
	w.World().set<engine::window::Canvas>({.width = 640, .height = 360});
	w.Step();
	const engine::window::Canvas canvas = w.World().get<RenderFrame>().settings.canvas;
	EXPECT_EQ(canvas.width, 640);
	EXPECT_EQ(canvas.height, 360);
}

TEST(RenderSettings, TheGamesConfigFileSetsThemAtStartUp) {
	const test_support::TempDirectory assets("render_settings_test");
	assets.Write("config/render.json", R"({"msaa_samples": 1})");
	test_support::EngineWorld w(assets.Path().string());
	EXPECT_EQ(w.World().get<RenderSettings>().msaa_samples, 1);
}

TEST(RenderSettings, ParsingKeepsTheDefaultsForWhatTheDocumentLeavesOut) {
	EXPECT_EQ(ParseRenderSettings(nlohmann::json::object()).msaa_samples, 4);
	EXPECT_EQ(ParseRenderSettings({{"msaa_samples", 1}}).msaa_samples, 1);
}

TEST(RenderSettings, ASampleCountOtherThanOneOrFourDrawsWithFour) {
	EXPECT_EQ(ParseRenderSettings({{"msaa_samples", 8}}).msaa_samples, 4);
	EXPECT_EQ(ParseRenderSettings({{"msaa_samples", 0}}).msaa_samples, 4);

	test_support::EngineWorld w;
	w.World().set<RenderSettings>({.msaa_samples = 2});
	w.Step();
	EXPECT_EQ(w.World().get<RenderFrame>().settings.msaa_samples, 4U);
}

TEST(RenderSettings, ShadowSettingsComeFromTheGamesConfigAndReachTheFrame) {
	const test_support::TempDirectory assets("render_settings_shadows");
	assets.Write("config/render.json", R"({"shadow_cascades": 2, "shadow_map_size": 512, "shadow_atlas_size": 1024,
			"max_shadowed_lights": 0})");
	test_support::EngineWorld w(assets.Path().string());
	w.Step();
	EXPECT_EQ(w.World().get<RenderFrame>().settings.shadow_cascades, 2U);
	EXPECT_EQ(w.World().get<RenderFrame>().settings.shadow_map_size, 512U);
	EXPECT_EQ(w.World().get<RenderFrame>().settings.shadow_atlas_size, 1024U);
	EXPECT_EQ(w.World().get<RenderFrame>().settings.max_shadowed_lights, 0U);
}

TEST(RenderSettings, TheDepthPrepassComesFromTheGamesConfigAndReachesTheFrame) {
	const test_support::TempDirectory assets("render_settings_prepass");
	assets.Write("config/render.json", R"({"depth_prepass": true})");
	test_support::EngineWorld w(assets.Path().string());
	w.Step();
	EXPECT_TRUE(w.World().get<RenderFrame>().settings.depth_prepass);
	EXPECT_EQ(ParseRenderSettings({{"depth_prepass", 1}}).depth_prepass, RenderSettings{}.depth_prepass);
}

TEST(RenderSettings, AShadowSettingOutOfRangeIsReplacedInAFileAndClampedInCode) {
	const RenderSettings defaults;
	EXPECT_EQ(defaults.shadow_cascades, 4);
	const RenderSettings parsed = ParseRenderSettings(
		{{"shadow_cascades", 5}, {"shadow_map_size", 100000}, {"shadow_atlas_size", 16384}, {"max_shadowed_lights", 17}}
	);
	EXPECT_EQ(parsed.shadow_cascades, defaults.shadow_cascades);
	EXPECT_EQ(parsed.shadow_map_size, defaults.shadow_map_size);
	EXPECT_EQ(parsed.shadow_atlas_size, defaults.shadow_atlas_size);
	EXPECT_EQ(parsed.max_shadowed_lights, 8);

	test_support::EngineWorld w;
	w.World().set<RenderSettings>(
		{.shadow_cascades = 0, .shadow_map_size = 1, .shadow_atlas_size = 100000, .max_shadowed_lights = -1}
	);
	w.Step();
	EXPECT_EQ(w.World().get<RenderFrame>().settings.shadow_cascades, 1U);
	EXPECT_EQ(w.World().get<RenderFrame>().settings.shadow_map_size, 256U);
	EXPECT_EQ(w.World().get<RenderFrame>().settings.shadow_atlas_size, 8192U);
	EXPECT_EQ(w.World().get<RenderFrame>().settings.max_shadowed_lights, 0U);
}

} // namespace
