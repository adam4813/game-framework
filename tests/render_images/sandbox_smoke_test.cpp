// Sandbox smoke tests on the WebGPU Renderer: each scene loads in a headless world, draws kFrames Frames offscreen on
// the software adapter, raises no WebGPU error, stops no script and leaves an image that isn't black. Not compared with
// goldens: the scenes move with game time and logic, which goldens leave out (#149, section 10).
#include <array>
#include <memory>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "engine_world.hpp"
#include "game/cube_scene.hpp"
#include "game/game.hpp"
#include "game/lights_scene.hpp"
#include "game/noise_scene.hpp"
#include "game/raycast_scene.hpp"
#include "game/shadows_scene.hpp"
#include "game/synth_scene.hpp"
#include "game/tilemap_scene.hpp"
#include "game/title_scene.hpp"
#include "game/translucent_scene.hpp"
#include "harness.hpp"

namespace render_images { namespace {

constexpr int kFrames = 30;
constexpr uint32_t kWidth = 320; // small, so a software adapter draws a scene quickly
constexpr uint32_t kHeight = 180;
constexpr int kBlack = 8;             // a channel at most this is black
constexpr double kMinLitShare = 0.05; // at least this share of the image isn't black

struct SmokeScene {
	std::string_view name;
	void (*activate)(const flecs::world&);
};

// Fails the test for each script that didn't compile or threw: the engine logs it, disables the script and carries on.
void ExpectScriptsRun(const flecs::world& world) {
	world.each([](const flecs::entity e, const engine::scripting::ScriptComponent& script) {
		EXPECT_EQ(script.error, engine::scripting::ScriptError::None)
			<< e.path().c_str()
			<< ": "
			<< script.error_message;
	});
}

// Activates the scene unless it already is: the Game module starts on Title.
template<typename Tag>
void Activate(const flecs::world& world) {
	const flecs::entity scene = engine::scene::FindScene<Tag>(world);
	if (!scene || !scene.template has<engine::scene::Active>()) {
		engine::scene::ActivateScene<Tag>(world);
	}
}

constexpr std::array<SmokeScene, 9> kScenes = {{
	{"Title", Activate<game::TitleSceneTag>},
	{"Cube", Activate<game::CubeSceneTag>},
	{"Lights", Activate<game::LightsSceneTag>},
	{"Noise", Activate<game::NoiseSceneTag>},
	{"Synth", Activate<game::SynthSceneTag>},
	{"Tilemap", Activate<game::TilemapSceneTag>},
	{"Translucent", Activate<game::TranslucentSceneTag>},
	{"Raycast", Activate<game::RaycastSceneTag>},
	{"Shadows", Activate<game::ShadowsSceneTag>},
}};

class SandboxSmoke : public testing::TestWithParam<SmokeScene> {};

TEST_P(SandboxSmoke, DrawsWithoutErrorsAndNotBlack) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	const int errors_before = ErrorCount();

	// Declared before the world, which owns the Renderer drawing into it.
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kWidth, kHeight);
	const std::string assets = GetOptions().assets.string();
	test_support::EngineWorld world(assets, [&](engine::EngineContext& context) {
		// Before the game's module: physics asks whether a Renderer exists.
		context.SetRenderer(std::make_unique<engine::render::WebGpuRenderer>(gpu->gpu, surface, assets));
		context.GetWorld()->import<game::GameModule>();
	});
	GetParam().activate(world.World());
	engine::render::IRenderer& renderer = *world.World().get<engine::EngineContextRef>().ptr->GetRenderer();
	const auto step = [&]() -> const engine::render::RenderFrame& {
		world.Step();
		return world.World().get<engine::render::RenderFrame>();
	};
	for (int frame = 1; frame < kFrames; ++frame) {
		renderer.Render(step());
	}
	const auto image = DrawUntilComplete(gpu->gpu, surface, renderer, step);
	ASSERT_TRUE(image) << image.error();
	KeepActual(std::string("smoke_") + std::string(GetParam().name), *image);

	ExpectScriptsRun(world.World());
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
	EXPECT_GE(LitShare(*image, kBlack), kMinLitShare) << GetParam().name << " drew a black image";
}

INSTANTIATE_TEST_SUITE_P(
	Scenes,
	SandboxSmoke,
	testing::ValuesIn(kScenes),
	[](const testing::TestParamInfo<SmokeScene>& info) { return std::string(info.param.name); }
);

}} // namespace render_images
