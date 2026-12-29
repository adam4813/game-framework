#include "title_scene.hpp"

#include <string>

#include "constants.hpp"
#include "engine/engine.hpp"
#include "lights_scene.hpp"
#include "noise_scene.hpp"
#include "raycast_scene.hpp"
#include "shadows_scene.hpp"
#include "synth_scene.hpp"
#include "tilemap_scene.hpp"
#include "translucent_scene.hpp"

using namespace engine;

namespace game {

void TitleScene::InitializePipeline(const flecs::world& world) {
	BuildPipelines(world, {.excluded_tag = world.id<scene::GameScene>(), .pausable = false});
}

void TitleScene::Load(flecs::world& world) {
	const auto& canvas = world.get<window::Canvas>();
	const auto w = static_cast<float>(canvas.width);
	const auto h = static_cast<float>(canvas.height);
	const std::string assetDir = world.get<window::AssetRoot>().path;

	// Root container spanning the screen; children are positioned in absolute screen coordinates.
	uiRoot_ = world.entity("TitleUI");
	uiRoot_.set<ui::UIRect>({{.x = 0.0F, .y = 0.0F, .w = w, .h = h}});

	// Title + hint text.
	std::ignore =
		ui::CreateLabel(
			world,
			{.x = 0.0F, .y = h / 2.0F - 200.0F, .w = w, .h = 64.0F},
			std::string(app::constants::kWindowTitle),
			64.0F
		)
			.set<ui::Label>(
				{.text = std::string(app::constants::kWindowTitle), .font_size = 64.0F, .color = core::colors::Title}
			)
			.child_of(uiRoot_);

	std::ignore =
		ui::CreateLabel(
			world,
			{.x = 0.0F, .y = h / 2.0F + 70.0F, .w = w, .h = 20.0F},
			"Press F1 for the debug menu",
			16.0F
		)
			.set<ui::Label>({.text = "Press F1 for the debug menu", .font_size = 16.0F, .color = core::colors::Subtle})
			.child_of(uiRoot_);

	// Play Cube button (left)
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F - 230.0F, .y = h / 2.0F - 20.0F, .w = 200.0F, .h = 56.0F},
					  "Play Cube",
					  [onPlay = onPlayPressed](const flecs::entity button) {
						  if (onPlay) {
							  onPlay(button.world());
						  }
					  }
	)
					  .set_name("PlayCubeButton")
					  .child_of(uiRoot_);

	// Play Tilemap button (right)
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F + 30.0F, .y = h / 2.0F - 20.0F, .w = 200.0F, .h = 56.0F},
					  "Play Tilemap",
					  [](const flecs::entity e) { scene::ActivateScene<TilemapSceneTag>(e.world()); }
	)
					  .set_name("PlayTilemapButton")
					  .child_of(uiRoot_);

	// Noise Demo button
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F - 100.0F, .y = h / 2.0F - 90.0F, .w = 200.0F, .h = 44.0F},
					  "Noise Demo",
					  [](const flecs::entity e) { scene::ActivateScene<NoiseSceneTag>(e.world()); }
	)
					  .set_name("NoiseDemoButton")
					  .child_of(uiRoot_);

	// Synth Demo button (procedural audio stream)
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F + 130.0F, .y = h / 2.0F - 90.0F, .w = 200.0F, .h = 44.0F},
					  "Synth Demo",
					  [](const flecs::entity e) { scene::ActivateScene<SynthSceneTag>(e.world()); }
	)
					  .set_name("SynthDemoButton")
					  .child_of(uiRoot_);

	// Translucent Demo button (the render translucent pass)
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F - 330.0F, .y = h / 2.0F - 90.0F, .w = 200.0F, .h = 44.0F},
					  "Translucent Demo",
					  [](const flecs::entity e) { scene::ActivateScene<TranslucentSceneTag>(e.world()); }
	)
					  .set_name("TranslucentDemoButton")
					  .child_of(uiRoot_);

	// Many Lights button (clustered point lights)
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F - 330.0F, .y = h / 2.0F + 52.0F, .w = 200.0F, .h = 44.0F},
					  "Many Lights",
					  [](const flecs::entity e) { scene::ActivateScene<LightsSceneTag>(e.world()); }
	)
					  .set_name("ManyLightsButton")
					  .child_of(uiRoot_);

	// Raycast Demo button (physics hit-scan against bodies and characters)
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F + 130.0F, .y = h / 2.0F + 52.0F, .w = 200.0F, .h = 44.0F},
					  "Raycast Demo",
					  [](const flecs::entity e) { scene::ActivateScene<RaycastSceneTag>(e.world()); }
	)
					  .set_name("RaycastDemoButton")
					  .child_of(uiRoot_);

	// Shadows Demo button (the sun's, a spot light's and a point light's shadows)
	std::ignore = ui::CreateButton(
					  world,
					  {.x = w / 2.0F - 330.0F, .y = h / 2.0F + 108.0F, .w = 200.0F, .h = 44.0F},
					  "Shadows Demo",
					  [](const flecs::entity e) { scene::ActivateScene<ShadowsSceneTag>(e.world()); }
	)
					  .set_name("ShadowsDemoButton")
					  .child_of(uiRoot_);

	// Script-bound button: it is created with no C++ handler; a script assigns its onClick via
	// SetOnClick (see assets/scripts/button_click_demo.as), demonstrating callback binding to a
	// flecs component's existing storage.
	const auto scriptButton = ui::CreateButton(
								  world,
								  {.x = w / 2.0F - 100.0F, .y = h / 2.0F + 52.0F, .w = 200.0F, .h = 48.0F},
								  "Script Button",
								  nullptr
	)
								  .set_name("ScriptButton")
								  .child_of(uiRoot_);
	world.entity("ButtonClickDemoScript")
		.child_of(scriptButton)
		.set<scripting::ScriptComponent>({.source_path = assetDir + "/scripts/button_click_demo.as"});

	// === Widget showcase panel (progress bar, spinner, scrollable list) ===
	const auto panel = ui::CreatePanel(
						   world,
						   {.x = w - 340.0F, .y = h / 2.0F - 175.0F, .w = 300.0F, .h = 350.0F},
						   {.color = core::colors::PanelBg, .roundness = 0.06F}
	)
						   .child_of(uiRoot_);

	std::ignore =
		ui::CreateLabel(world, {.x = w - 340.0F, .y = h / 2.0F - 168.0F, .w = 300.0F, .h = 28.0F}, "UI Widgets", 22.0F)
			.set<ui::Label>({.text = "UI Widgets", .font_size = 22.0F, .color = core::colors::Title})
			.child_of(panel);

	// Progress bar driven live by a script (see assets/scripts/ui_demo.as).
	const auto bar =
		ui::CreateProgressBar(world, {.x = w - 320.0F, .y = h / 2.0F - 125.0F, .w = 260.0F, .h = 26.0F}, {})
			.set_name("DemoProgress")
			.child_of(panel);
	world.entity("UIDemoScript")
		.child_of(bar)
		.set<scripting::ScriptComponent>({.source_path = assetDir + "/scripts/ui_demo.as"});

	// Loading spinner + label.
	std::ignore =
		ui::CreateSpinner(world, {.x = w - 320.0F, .y = h / 2.0F - 92.0F, .w = 56.0F, .h = 56.0F}, {}).child_of(panel);
	const auto loading =
		ui::CreateLabel(world, {.x = w - 256.0F, .y = h / 2.0F - 92.0F, .w = 190.0F, .h = 56.0F}, "Loading...", 18.0F)
			.set<ui::Label>(
				{.text = "Loading...", .font_size = 18.0F, .color = core::colors::Text, .align = ui::TextAlign::Left}
			)
			.child_of(panel);

	// Scrollable list: a ScrollRect clipping a vertical Stack of item buttons. Clicking an item
	// updates the loading label — a button-updates-another-component interaction.
	const auto scroll =
		ui::CreateScrollRect(world, {.x = w - 320.0F, .y = h / 2.0F - 15.0F, .w = 260.0F, .h = 175.0F}, {})
			.child_of(panel);
	const auto list = ui::CreateStack(
						  world,
						  {.x = w - 320.0F, .y = h / 2.0F - 15.0F, .w = 260.0F, .h = 0.0F},
						  {.direction = ui::StackDirection::Vertical, .spacing = 6.0F, .padding = 6.0F}
	)
						  .child_of(scroll);
	for (int i = 1; i <= 10; ++i) {
		const std::string label = "Item " + std::to_string(i);
		std::ignore =
			ui::CreateButton(world, {.x = 0.0F, .y = 0.0F, .w = 0.0F, .h = 34.0F}, label, [loading, i](flecs::entity) {
				loading.get_mut<ui::Label>().text = "Picked item " + std::to_string(i);
			}).child_of(list);
	}

	// UI data-binding demo authored entirely in JSON (see assets/levels/ui_widgets_demo.level.json):
	// a closed Modal of data-bound widgets, opened by this button and dismissed by clicking outside.
	// The modal entity is looked up under uiRoot_ at click time.
	std::ignore = level::LoadLevel(world, assets::ResolveAsset(world, "levels/ui_widgets_demo.level.json"), uiRoot_);
	std::ignore =
		ui::CreateButton(
			world,
			{.x = 40.0F, .y = 20.0F, .w = 180.0F, .h = 40.0F},
			"UI Demo",
			[root = uiRoot_](const flecs::entity&) {
				if (const flecs::entity modal = root.lookup("UIBindingDemoModal"); modal && modal.has<ui::Modal>()) {
					modal.get_mut<ui::Modal>().open = true;
				}
			}
		)
			.set_name("UIDemoButton")
			.child_of(uiRoot_);

	// Script-built UI demo: a host whose script creates a panel/label/button via the Create* script
	// factories (see assets/scripts/ui_factory_demo.as). The host carries a full-screen UIRect and
	// the script parents its widgets to the host (not the title root), so the whole demo subtree is
	// destroyed with uiRoot_ on Unload — scoping it to the title scene (no cross-scene leak).
	world.entity("UIFactoryDemoHost")
		.child_of(uiRoot_)
		.set<ui::UIRect>({{.x = 0.0F, .y = 0.0F, .w = w, .h = h}})
		.set<scripting::ScriptComponent>({.source_path = assetDir + "/scripts/ui_factory_demo.as"});

	// Settings modal (volume, mutes, fullscreen), opened by a button.
	const flecs::entity settingsModal = settings::BuildSettingsModal(world, uiRoot_, w, h);
	std::ignore = ui::CreateButton(
					  world,
					  {.x = 40.0F, .y = 70.0F, .w = 180.0F, .h = 40.0F},
					  "Settings",
					  [settingsModal](flecs::entity) { settingsModal.get_mut<ui::Modal>().open = true; }
	)
					  .set_name("SettingsButton")
					  .child_of(uiRoot_);
}

void TitleScene::Unload(flecs::world&) {
	if (uiRoot_) {
		uiRoot_.destruct();
		uiRoot_ = flecs::entity{};
	}
}

} // namespace game
