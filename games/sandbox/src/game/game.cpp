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
#include "scene_list.hpp"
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
	// The keys every scene and script reads, as named Actions.
	input::LoadActions(world, "input/actions.json");

	// Settings: the engine's "audio" section plus the sandbox's own "display" one, saved in one slot.
	RegisterDisplaySettings(world);
	settings::LoadSettings(world, "sandbox_settings");

	world.component<GameData>();
	world.set<GameData>({});

	// Worked example of the JSON save system: registers the save schema and the script-facing save
	// verbs used by assets/scripts/save_demo.as.
	RegisterMetaSaveExample(world);

	// Register the default button click sound.
	ui::SetDefaultClickSound(world, "audio/sfx/click.wav");

	// Each scene below joins the title scene's list, in this order.
	RegisterSceneList(world);
	scene::RegisterScene<TitleSceneTag>(world, std::make_shared<TitleScene>());

	{
		RegisterCubeStress(world);
		const auto cubeScene = std::make_shared<CubeScene>();
		cubeScene->onQuitPressed = [](const flecs::world& w) { scene::ActivateScene<TitleSceneTag>(w); };
		scene::RegisterScene<CubeSceneTag>(world, cubeScene);
		AddToSceneList(
			world,
			{.name = "Play Cube",
			 .activate = scene::ActivateScene<CubeSceneTag>,
			 .description = "Level JSON, scripts, materials, lights and particles"}
		);
	}

	{
		const auto tilemapScene = std::make_shared<TilemapScene>();
		tilemapScene->RegisterLoaders(world);
		scene::RegisterScene<TilemapSceneTag>(world, tilemapScene);
		AddToSceneList(
			world,
			{.name = "Play Tilemap",
			 .activate = scene::ActivateScene<TilemapSceneTag>,
			 .description = "Tiles, pathfinding, behavior trees and dialog"}
		);
	}

	{
		const auto noiseScene = std::make_shared<NoiseScene>();
		noiseScene->onBackPressed = [](const flecs::world& w) { scene::ActivateScene<TitleSceneTag>(w); };
		scene::RegisterScene<NoiseSceneTag>(world, noiseScene);
		AddToSceneList(
			world,
			{.name = "Noise Demo",
			 .activate = scene::ActivateScene<NoiseSceneTag>,
			 .description = "Noise types and their settings, live"}
		);
	}

	{
		const auto synthScene = std::make_shared<SynthScene>();
		synthScene->onBackPressed = [](const flecs::world& w) { scene::ActivateScene<TitleSceneTag>(w); };
		scene::RegisterScene<SynthSceneTag>(world, synthScene);
		AddToSceneList(
			world,
			{.name = "Synth Demo",
			 .activate = scene::ActivateScene<SynthSceneTag>,
			 .description = "A procedural audio stream with live controls"}
		);
	}

	scene::RegisterScene<TranslucentSceneTag>(world, std::make_shared<TranslucentScene>());
	AddToSceneList(
		world,
		{.name = "Translucent Demo",
		 .activate = scene::ActivateScene<TranslucentSceneTag>,
		 .description = "Translucent models and a surface shader"}
	);

	LightsScene::RegisterComponents(world);
	scene::RegisterScene<LightsSceneTag>(world, std::make_shared<LightsScene>());
	AddToSceneList(
		world,
		{.name = "Many Lights",
		 .activate = scene::ActivateScene<LightsSceneTag>,
		 .description = "Clustered point lights and their cost"}
	);

	RaycastScene::RegisterComponents(world);
	scene::RegisterScene<RaycastSceneTag>(world, std::make_shared<RaycastScene>());
	AddToSceneList(
		world,
		{.name = "Raycast Demo",
		 .activate = scene::ActivateScene<RaycastSceneTag>,
		 .description = "Physics raycasts and sphere casts"}
	);

	scene::RegisterScene<ShadowsSceneTag>(world, std::make_shared<ShadowsScene>());
	AddToSceneList(
		world,
		{.name = "Shadows Demo",
		 .activate = scene::ActivateScene<ShadowsSceneTag>,
		 .description = "Sun, spot light and point light shadows"}
	);

	scene::ActivateScene<TitleSceneTag>(world);

	spdlog::info("[GameModule] Registered sandbox scenes and activated the title scene");
}

} // namespace game
