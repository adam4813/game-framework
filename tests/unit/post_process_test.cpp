// PostProcess and Environment: a level's exposure, tone curve and environment light, from its JSON into the RenderFrame, for that level only.

#include <memory>
#include <string>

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

// Runs `source` as a script on an entity of its own for `frames` Frames.
void RunScript(test_support::EngineWorld& w, const std::string& source, const int frames = 2) {
	const flecs::entity host = w.World().entity("Host");
	const flecs::entity script =
		w.World().entity().child_of(host).set<engine::scripting::ScriptComponent>({.inline_source = source});
	w.Step(frames);
	const auto& ran = script.get<engine::scripting::ScriptComponent>();
	EXPECT_EQ(ran.error, engine::scripting::ScriptError::None) << ran.error_message;
}

TEST(LevelLookScript, AScriptChangesOneFieldAndKeepsTheRest) {
	test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), kBrightLevel);
	RunScript(w, R"(
		void OnInit(Entity self) {
			PostProcess post = GetPostProcess();
			post.exposure = -2.0f;
			SetPostProcess(post);
			Environment environment = GetEnvironment();
			environment.sky = Rgba(50, 60, 70, 255);
			SetEnvironment(environment);
		}
	)");

	EXPECT_FLOAT_EQ(Drawn(w.World()).exposure, -2.0F);
	EXPECT_FLOAT_EQ(Drawn(w.World()).bloom, 0.2F);
	const auto& environment = w.World().get<RenderFrame>().environment;
	EXPECT_EQ(environment.sky.g, 60);
	EXPECT_EQ(environment.ground.r, 7);
	EXPECT_FLOAT_EQ(environment.intensity, 0.9F);
}

TEST(LevelLookScript, WhatNoLevelSetReadsAsTheEnginesDefaults) {
	test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), kPlainLevel);
	RunScript(w, R"(
		void OnInit(Entity self) {
			SetPostProcess(GetPostProcess());
			SetEnvironment(GetEnvironment());
		}
	)");

	EXPECT_FLOAT_EQ(Drawn(w.World()).bloom, 0.04F);
	EXPECT_FLOAT_EQ(w.World().get<RenderFrame>().environment.intensity, 0.35F);
	EXPECT_EQ(w.World().get<RenderFrame>().environment.sky.b, 150);
}

TEST(LevelLookScript, AScriptSwapsTheEnvironmentImageAndTakesItAway) {
	const test_support::TempDirectory dir{"environment_image_script_test"};
	dir.Write("sky.hdr", kHdr);
	test_support::EngineWorld w{dir.Path().generic_string()};
	RunScript(w, "void OnInit(Entity self) { SetEnvironmentImage('sky.hdr'); }");

	const flecs::entity image = w.World().entity(w.World().get<RenderFrame>().environment.image);
	ASSERT_TRUE(image.is_valid());
	EXPECT_EQ(image.get<engine::assets::ImageData>().light.size(), 2U);

	// What the getter returns can be set back.
	RunScript(w, "void OnInit(Entity self) { SetEnvironmentImage(GetEnvironmentImage()); }");
	EXPECT_EQ(w.World().get<RenderFrame>().environment.image, image.id());

	RunScript(w, "void OnInit(Entity self) { SetEnvironmentImage(''); }");
	EXPECT_EQ(w.World().get<RenderFrame>().environment.image, 0U);
}

TEST(ScriptMath, TheUsualFunctionsWorkOnFloats) {
	test_support::EngineWorld w;
	RunScript(w, R"(
		void OnInit(Entity self) {
			PostProcess post = GetPostProcess();
			post.exposure = sin(0.5f) + sqrt(abs(-4.0f));
			post.tone_desaturation = pow(0.5f, 2.0f);
			post.bloom = fraction(3.5f) * floor(1.9f);
			SetPostProcess(post);
		}
	)");

	const auto& post = w.World().get<PostProcess>();
	EXPECT_NEAR(post.exposure, 2.479426F, 1e-5F);
	EXPECT_FLOAT_EQ(post.tone_desaturation, 0.25F);
	EXPECT_FLOAT_EQ(post.bloom, 0.5F);
}

} // namespace
