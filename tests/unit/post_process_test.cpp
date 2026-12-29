// PostProcess: a level's exposure and tone curve settings, from its JSON into the RenderFrame, for that level only.

#include <memory>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::render::AmbientLight;
using engine::render::PostProcess;
using engine::render::RenderFrame;

namespace {

constexpr auto kBrightLevel = R"({"singletons": {
	"post_process": {"exposure": 1.5, "tone_desaturation": 0.1},
	"ambient_light": {"color": [1, 2, 3, 255], "intensity": 0.9}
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
	EXPECT_EQ(world.get<RenderFrame>().environment.ambient_color.r, AmbientLight{}.color.r);

	engine::scene::ActivateScene<BrightTag>(world); // a scene that comes back has its own again
	w.Step();
	EXPECT_FLOAT_EQ(Drawn(world).exposure, 1.5F);
}

} // namespace
