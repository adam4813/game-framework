// PostProcess and Environment: a level's exposure, tone curve and environment light, from its JSON into the RenderFrame, for that level only.

#include <memory>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "scoped_default_logger.hpp"
#include "temp_directory.hpp"

using engine::render::Environment;
using engine::render::PostProcess;
using engine::render::RenderFrame;

namespace {

constexpr auto kBrightLevel = R"({"singletons": {
	"post_process": {"exposure": 1.5, "tone_desaturation": 0.1, "bloom": 0.2},
	"environment": {"sky": [1, 2, 3, 255], "horizon": [4, 5, 6, 255], "ground": [7, 8, 9, 255],
		"intensity": 0.9, "rotation": 0.5}
}, "entities": []})";
constexpr auto kPlainLevel = R"({"singletons": {}, "entities": []})";

// A scene that loads one level and undoes nothing of it itself.
struct LevelScene final : engine::scene::SceneBase {
	const char* level;

	explicit LevelScene(const char* source) : level(source) {}

	void Load(flecs::world& world) override { engine::level::LoadLevelFromSource(world, level); }
	void Unload(flecs::world&) override {}
};
struct BrightTag {};
struct PlainTag {};

const PostProcess& Drawn(const flecs::world& world) { return world.get<RenderFrame>().post_process; }

TEST(PostProcess, ALevelsFieldsReachTheFrameAndALevelWithoutThemGetsTheDefaults) {
	test_support::EngineWorld plain;
	engine::level::LoadLevelFromSource(plain.World(), kPlainLevel);
	plain.Step();
	EXPECT_EQ(Drawn(plain.World()).exposure, 0.0F);
	EXPECT_EQ(Drawn(plain.World()).tone_desaturation, 0.0F);
	EXPECT_FLOAT_EQ(Drawn(plain.World()).bloom, 0.04F);

	test_support::EngineWorld bright;
	engine::level::LoadLevelFromSource(bright.World(), kBrightLevel);
	bright.Step();
	EXPECT_FLOAT_EQ(Drawn(bright.World()).exposure, 1.5F);
	EXPECT_FLOAT_EQ(Drawn(bright.World()).tone_desaturation, 0.1F);
	EXPECT_FLOAT_EQ(Drawn(bright.World()).bloom, 0.2F);
}

TEST(Environment, ALevelsGradientReachesTheFrameAndALevelWithoutOneGetsTheDefault) {
	test_support::EngineWorld plain;
	engine::level::LoadLevelFromSource(plain.World(), kPlainLevel);
	plain.Step();
	const auto& unset = plain.World().get<RenderFrame>().environment;
	constexpr engine::core::Rgba kDefault{.r = 120, .g = 130, .b = 150, .a = 255};
	EXPECT_EQ(unset.sky, kDefault);
	EXPECT_EQ(unset.horizon, kDefault);
	EXPECT_EQ(unset.ground, kDefault);
	EXPECT_FLOAT_EQ(unset.intensity, 0.35F);

	test_support::EngineWorld bright;
	engine::level::LoadLevelFromSource(bright.World(), kBrightLevel);
	bright.Step();
	const auto& set = bright.World().get<RenderFrame>().environment;
	EXPECT_EQ(set.sky.r, 1);
	EXPECT_EQ(set.horizon.r, 4);
	EXPECT_EQ(set.ground.r, 7);
	EXPECT_FLOAT_EQ(set.intensity, 0.9F);
	EXPECT_FLOAT_EQ(set.rotation, 0.5F);
}

constexpr auto kImageLevel = R"({"singletons": {
	"environment": {"image": "sky.hdr", "draw_background": true}
}, "entities": []})";
// Two texels: a flat Radiance file.
const std::string kHdr =
	std::string{"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n"} + "\x80\x40\x20\x81\x10\x20\x40\x80";

TEST(Environment, ALevelsImageLoadsAndLeavesWithItsScene) {
	const test_support::TempDirectory dir{"environment_image_test"};
	dir.Write("sky.hdr", kHdr);
	const test_support::ScopedDefaultLogger log;
	test_support::EngineWorld w{dir.Path(".")};
	flecs::world& world = w.World();
	engine::scene::RegisterScene<BrightTag>(world, std::make_shared<LevelScene>(kImageLevel));
	engine::scene::RegisterScene<PlainTag>(world, std::make_shared<LevelScene>(kPlainLevel));

	engine::scene::ActivateScene<BrightTag>(world);
	w.Step(2);
	const auto& drawn = world.get<RenderFrame>().environment;
	EXPECT_TRUE(drawn.draw_background);
	const flecs::entity image = world.entity(drawn.image);
	ASSERT_NE(drawn.image, 0U);
	EXPECT_EQ(image.get<engine::assets::ImageData>().light.size(), 2U);
	EXPECT_EQ(log.Output().find("[error]"), std::string::npos) << log.Output();

	engine::scene::ActivateScene<PlainTag>(world);
	w.Step(2);
	EXPECT_EQ(world.get<RenderFrame>().environment.image, 0U);
	EXPECT_FALSE(world.get<RenderFrame>().environment.draw_background);
	EXPECT_FALSE(image.is_alive()); // nothing else used it
}

TEST(Environment, AMissingOrBrokenImageIsLoggedOnceAndLeavesTheDefaultGradient) {
	for (const bool missing : {true, false}) {
		const test_support::TempDirectory dir{"environment_image_test"};
		if (!missing) dir.Write("sky.hdr", kHdr.substr(0, 20));
		const test_support::ScopedDefaultLogger log;
		test_support::EngineWorld w{dir.Path(".")};
		engine::level::LoadLevelFromSource(w.World(), kImageLevel);
		w.Step(3);
		EXPECT_EQ(w.World().get<RenderFrame>().environment.sky, Environment{}.sky);
		const std::string output = log.Output();
		const size_t line = output.find("[error]");
		ASSERT_NE(line, std::string::npos) << output;
		EXPECT_NE(output.find("sky.hdr", line), std::string::npos) << output;
		EXPECT_EQ(output.find("[error]", line + 1), std::string::npos) << output;
	}
}

TEST(PostProcess, ValuesTheTargetCantHoldAreClamped) {
	test_support::EngineWorld w;
	w.World().set<PostProcess>({.exposure = -50.0F, .tone_desaturation = -1.0F, .bloom = -1.0F});
	w.Step();
	EXPECT_EQ(Drawn(w.World()).exposure, -engine::render::kMaxExposure);
	EXPECT_EQ(Drawn(w.World()).tone_desaturation, 0.0F);
	EXPECT_EQ(Drawn(w.World()).bloom, 0.0F);
}

TEST(PostProcess, TheNextSceneDoesNotInheritTheLevelsLook) {
	test_support::EngineWorld w;
	flecs::world& world = w.World();
	engine::scene::RegisterScene<BrightTag>(world, std::make_shared<LevelScene>(kBrightLevel));
	engine::scene::RegisterScene<PlainTag>(world, std::make_shared<LevelScene>(kPlainLevel));

	engine::scene::ActivateScene<BrightTag>(world);
	w.Step();
	EXPECT_FLOAT_EQ(Drawn(world).exposure, 1.5F);

	engine::scene::ActivateScene<PlainTag>(world);
	w.Step();
	EXPECT_EQ(Drawn(world).exposure, 0.0F);
	EXPECT_EQ(world.get<RenderFrame>().environment.sky, Environment{}.sky);
	EXPECT_EQ(world.get<RenderFrame>().environment.intensity, Environment{}.intensity);

	engine::scene::ActivateScene<BrightTag>(world); // a scene that comes back has its own again
	w.Step();
	EXPECT_FLOAT_EQ(Drawn(world).exposure, 1.5F);
}

} // namespace
