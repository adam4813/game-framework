// PostProcess and Environment: a level's exposure, tone curve and environment light, from its JSON into the RenderFrame, for that level only.

#include <memory>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::render::Environment;
using engine::render::PostProcess;
using engine::render::RenderFrame;

namespace {

constexpr auto kBrightLevel = R"({"singletons": {
	"post_process": {"exposure": 1.5, "tone_desaturation": 0.1},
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

TEST(PostProcess, ALevelsExposureReachesTheFrameAndALevelWithoutOneGetsZero) {
	test_support::EngineWorld plain;
	engine::level::LoadLevelFromSource(plain.World(), kPlainLevel);
	plain.Step();
	EXPECT_EQ(Drawn(plain.World()).exposure, 0.0F);
	EXPECT_EQ(Drawn(plain.World()).tone_desaturation, 0.0F);

	test_support::EngineWorld bright;
	engine::level::LoadLevelFromSource(bright.World(), kBrightLevel);
	bright.Step();
	EXPECT_FLOAT_EQ(Drawn(bright.World()).exposure, 1.5F);
	EXPECT_FLOAT_EQ(Drawn(bright.World()).tone_desaturation, 0.1F);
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

TEST(PostProcess, ValuesTheTargetCantHoldAreClamped) {
	test_support::EngineWorld w;
	w.World().set<PostProcess>({.exposure = -50.0F, .tone_desaturation = -1.0F});
	w.Step();
	EXPECT_EQ(Drawn(w.World()).exposure, -engine::render::kMaxExposure);
	EXPECT_EQ(Drawn(w.World()).tone_desaturation, 0.0F);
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
