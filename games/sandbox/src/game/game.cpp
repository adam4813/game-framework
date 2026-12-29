#include "game.hpp"

#include <memory>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "cube_scene.hpp"
#include "display_settings.hpp"
#include "engine/engine.hpp"
#include "lights_scene.hpp"
#include "meta_save_example.hpp"
#include "noise_scene.hpp"
#include "raycast_scene.hpp"
#include "shadows_scene.hpp"
#include "synth_scene.hpp"
#include "tilemap_scene.hpp"
#include "title_scene.hpp"
#include "translucent_scene.hpp"

using namespace engine;

namespace game {

GameModule::GameModule(flecs::world& world) {
	// Import engine subsystems used by sandbox scenes.
	auto& registry = world.get<EngineContextRef>().ptr->GetModuleRegistry();
	registry.Import(
		world,
		{"ai", "physics", "noise", "pathfinding", "save", "tilemap", "particles", "dialog", "settings"}
	);
	// Settings: the engine's "audio" section plus the sandbox's own "display" one, saved in one slot.
	RegisterDisplaySettings(world);
	settings::LoadSettings(world, "sandbox_settings");

	world.component<GameData>();
	world.set<GameData>({});

	// Worked example of the JSON save system: registers the save schema and the script-facing save
	// verbs used by assets/scripts/save_demo.as.
	RegisterMetaSaveExample(world);

	// Register the default button click sound.
	ui::SetDefaultClickSound(world, assets::ResolveAsset(world, "audio/sfx/click.wav"));

	{
		const auto titleScene = std::make_shared<TitleScene>();
		titleScene->onPlayPressed = [](const flecs::world& w) { scene::ActivateScene<CubeSceneTag>(w); };
		scene::RegisterScene<TitleSceneTag>(world, titleScene);
	}

	{
		RegisterCubeStress(world);
		const auto cubeScene = std::make_shared<CubeScene>();
		cubeScene->onQuitPressed = [](const flecs::world& w) { scene::ActivateScene<TitleSceneTag>(w); };
		scene::RegisterScene<CubeSceneTag>(world, cubeScene);
	}

	{
		const auto tilemapScene = std::make_shared<TilemapScene>();
		tilemapScene->RegisterLoaders(world);
		scene::RegisterScene<TilemapSceneTag>(world, tilemapScene);
	}

	{
		const auto noiseScene = std::make_shared<NoiseScene>();
		noiseScene->onBackPressed = [](const flecs::world& w) { scene::ActivateScene<TitleSceneTag>(w); };
		scene::RegisterScene<NoiseSceneTag>(world, noiseScene);
	}

	{
		const auto synthScene = std::make_shared<SynthScene>();
		synthScene->onBackPressed = [](const flecs::world& w) { scene::ActivateScene<TitleSceneTag>(w); };
		scene::RegisterScene<SynthSceneTag>(world, synthScene);
	}

	scene::RegisterScene<TranslucentSceneTag>(world, std::make_shared<TranslucentScene>());

	LightsScene::RegisterComponents(world);
	scene::RegisterScene<LightsSceneTag>(world, std::make_shared<LightsScene>());

	RaycastScene::RegisterComponents(world);
	scene::RegisterScene<RaycastSceneTag>(world, std::make_shared<RaycastScene>());

	scene::RegisterScene<ShadowsSceneTag>(world, std::make_shared<ShadowsScene>());

	scene::ActivateScene<TitleSceneTag>(world);

	spdlog::info("[GameModule] Registered sandbox scenes and activated the title scene");
}

} // namespace game
