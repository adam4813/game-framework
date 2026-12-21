#include "cube_scene.hpp"

#include <array>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <spdlog/spdlog.h>

#include "engine/engine.hpp"
#include "game.hpp"

using namespace engine;

namespace game {

namespace {

// The draw-call stress's item count each key picks: the parity bar's 5,200 and 20,000 (#299), and off.
constexpr std::array<std::pair<int, int>, 3> kStressKeys{{
	{input::KeyCode::Key7, 0},
	{input::KeyCode::Key8, 5200},
	{input::KeyCode::Key9, 20000},
}};
constexpr float kStressSpinRadiansPerSecond = 1.0F;

constexpr int kRuntimeTextureSize = 8;
constexpr float kRuntimeTextureInterval = 1.0F; // seconds between refills

constexpr std::array<core::Rgba, 4> kRuntimeTexturePalette{{
	{.r = 230, .g = 80, .b = 60, .a = 255},
	{.r = 240, .g = 200, .b = 70, .a = 255},
	{.r = 70, .g = 170, .b = 110, .a = 255},
	{.r = 60, .g = 110, .b = 220, .a = 255},
}};

// Depth-tested 3D lines: one runs behind the resting FallingCube, so its middle is hidden by the cube; the other
// slopes down through the floor, so the part below the floor's top is hidden. The points depend on
// assets/levels/demo.level.json: the Camera at (0, 5, 5) looking at the origin, the 1 m FallingCube resting on the
// Floor at the origin, and the Floor's top face at y = 0.25. Move those and these lines no longer pass behind them.
constexpr std::array<render::Line3D, 2> kOccludedLines{{
	{.from = {-3.0F, 0.75F, -1.0F}, .to = {3.0F, 0.75F, -1.0F}, .color = {.r = 40, .g = 220, .b = 255, .a = 255}},
	{.from = {-4.0F, -1.5F, 1.5F}, .to = {4.0F, 1.5F, 1.5F}, .color = {.r = 255, .g = 60, .b = 200, .a = 255}},
}};

// RGBA8 checkerboard for the runtime albedo demo. Each step picks the next pair of palette colors and shifts the
// checker by one cell, so every refill is visibly different.
std::vector<uint8_t> FillRuntimeTexture(const int step) {
	const auto& a = kRuntimeTexturePalette[static_cast<size_t>(step) % kRuntimeTexturePalette.size()];
	const auto& b = kRuntimeTexturePalette[static_cast<size_t>(step + 1) % kRuntimeTexturePalette.size()];
	std::vector<uint8_t> rgba(static_cast<size_t>(kRuntimeTextureSize * kRuntimeTextureSize * 4));
	for (int y = 0; y < kRuntimeTextureSize; ++y) {
		for (int x = 0; x < kRuntimeTextureSize; ++x) {
			const auto& c = (x + y + step) % 2 == 0 ? a : b;
			const auto i = static_cast<size_t>((y * kRuntimeTextureSize + x) * 4);
			rgba[i + 0] = c.r;
			rgba[i + 1] = c.g;
			rgba[i + 2] = c.b;
			rgba[i + 3] = c.a;
		}
	}
	return rgba;
}

} // namespace

void CubeScene::Load(flecs::world& world) {
	// Restore the debug-menu default each activation — Unload disables it, so without this it would
	// stay off after the first Game→Title→Game round-trip.
	world.get_mut<GameData>().showDebugMenu = true;

	// A single scene-root entity owns every demo entity (via child_of), so Unload can tear the
	// whole tree down with one destruct — no hand-maintained cleanup list to keep in sync.
	sceneRoot_ = world.entity("CubeSceneRoot");
	SetupPhysicsDemo(world);
	SetupRuntimeAlbedo(world);
	BuildUI(world);

	world.set<CubeStress>({});
	appliedStress_ = {};
	frameTimes_ = {};
	// Spins the stress groups' parents, so their children's WorldTransforms change every Frame.
	world.system<spatial::Transform>("CubeStressSpin")
		.kind(flecs::OnUpdate)
		.with<CubeStressMover>()
		.each([](const flecs::iter& it, size_t, spatial::Transform& transform) {
			transform.rotation.y += kStressSpinRadiansPerSecond * it.delta_time();
		})
		.add<ecs::Pausable>()
		.child_of(sceneRoot_);
}

void CubeScene::SetupPhysicsDemo(const flecs::world& world) const {
	// The 3D physics demo is authored declaratively in assets/levels/demo.level.json: camera, a
	// sun light with its hue-cycle script, the floor, the falling cube (with its jump/spin/particle
	// scripts, particle emitter and jump sound), a timer-tween sphere and the save-system demo
	// script. Loading it under sceneRoot_ keeps the whole tree owned by one entity, so Unload tears
	// it down with a single destruct — the same ownership the imperative setup had, now data-driven.
	level::LoadLevel(world, assets::ResolveAsset(world, "levels/demo.level.json"), sceneRoot_);
}

// Shows an image made at runtime as the albedo of the level's lit RuntimeAlbedoQuad. A runtime image Asset has no
// path, so the quad's Albedo pair doesn't own it: this scene destroys it in Unload. It uploads unfiltered (nearest),
// which keeps the checker cells crisp.
void CubeScene::SetupRuntimeAlbedo(const flecs::world& world) {
	const auto quad = sceneRoot_.lookup("RuntimeAlbedoQuad");
	if (!quad) {
		spdlog::warn("[CubeScene] RuntimeAlbedoQuad missing from the demo level; runtime albedo demo skipped");
		return;
	}
	runtimeTextureStep_ = 0;
	runtimeTextureTimer_ = 0.0F;
	runtimeTexture_ = assets::CreateImage(world, kRuntimeTextureSize, kRuntimeTextureSize, FillRuntimeTexture(0));
	quad.add<render::Albedo>(runtimeTexture_);
}

// Refills the runtime albedo once a second by writing the image's pixels and bumping its version; the drawing side
// rewrites the GPU texture in place.
void CubeScene::TickRuntimeAlbedo(const float deltaTime) {
	if (!runtimeTexture_) {
		return;
	}
	runtimeTextureTimer_ += deltaTime;
	if (runtimeTextureTimer_ < kRuntimeTextureInterval) {
		return;
	}
	runtimeTextureTimer_ -= kRuntimeTextureInterval;
	++runtimeTextureStep_;
	assets::UpdateImage(runtimeTexture_, FillRuntimeTexture(runtimeTextureStep_));
}

void CubeScene::BuildUI(const flecs::world& world) {
	const auto& canvas = world.get<window::Canvas>();
	const auto w = static_cast<float>(canvas.width);
	const auto h = static_cast<float>(canvas.height);

	uiRoot_ = world.entity("GameUI");
	uiRoot_.set<ui::UIRect>({{.x = 0.0F, .y = 0.0F, .w = w, .h = h}});

	// HUD container — toggled visible/hidden by Tick based on pause state.
	hud_ = world.entity("GameHUD")
			   .set<ui::UIRect>({{.x = 0.0F, .y = 0.0F, .w = w, .h = h}})
			   .set<ui::UIElement>({.z_index = 0, .visible = true})
			   .child_of(uiRoot_);

	std::ignore = ui::CreateLabel(world, {.x = 0.0F, .y = h / 2.0F - 100.0F, .w = w, .h = 48.0F}, "Game Scene", 48.0F)
					  .set<ui::Label>({.text = "Game Scene", .font_size = 48.0F, .color = core::colors::Title})
					  .child_of(hud_);

	std::ignore = ui::CreateLabel(world, {.x = 0.0F, .y = h / 2.0F, .w = w, .h = 20.0F}, "Press ESC to pause", 16.0F)
					  .set<ui::Label>(
						  {.text = "ESC: pause  |  Space/Click: jump  |  P: toggle particles  |  T: texture  |  "
								   "7-9: draw stress 0, 5,200, 20,000  |  U: uncap",
						   .font_size = 16.0F,
						   .color = core::colors::Subtle}
					  )
					  .child_of(hud_);

	// Pause menu, composed as a prompt (Modal + Stack + buttons). Starts closed; Tick opens it
	// while the scene is paused.
	pauseModal_ =
		ui::CreatePrompt(
			world,
			{.x = w / 2.0F - 260.0F, .y = h / 2.0F - 130.0F, .w = 520.0F, .h = 240.0F},
			"Paused",
			"",
			{
				{.label = "Resume", .on_click = [](const flecs::entity e) { e.world().remove<scene::Paused>(); }},
				{.label = "Settings",
				 .on_click = [this](flecs::entity) { settingsModal_.get_mut<ui::Modal>().open = true; }},
				{.label = "Quit to Title",
				 .on_click =
					 [onQuit = onQuitPressed](const flecs::entity button) {
						 if (onQuit) {
							 onQuit(button.world());
						 }
					 }},
			}
		)
			.set<ui::Modal>({.open = false})
			.child_of(uiRoot_);
	settingsModal_ = settings::BuildSettingsModal(world, uiRoot_, w, h);
}

void CubeScene::TickStress(const flecs::world& world, const float deltaTime) {
	if (!world.has<CubeStress>()) return;
	auto& stress = world.get_mut<CubeStress>();
	if (stress.items != appliedStress_.items) {
		if (stressRoot_) world.entity(stressRoot_).destruct();
		stressRoot_ = stress.items > 0 ? SpawnCubeStress(world, sceneRoot_, stress.items) : flecs::entity{};
	}
	if (stress.uncapped != appliedStress_.uncapped) SetFrameRateUncapped(world, stress.uncapped);
	appliedStress_ = stress;
	if (const auto ms = frameTimes_.Add(deltaTime)) stress.frame_ms = *ms;
}

void CubeScene::Tick(const flecs::world& world, const float deltaTime) {
	const bool paused = world.has<scene::Paused>();
	if (!paused) {
		TickRuntimeAlbedo(deltaTime);
	}
	TickStress(world, deltaTime);
	// The LineQueue is cleared after each draw, so the lines are pushed every frame.
	if (world.has<render::LineQueue>()) {
		auto& lines = world.get_mut<render::LineQueue>().lines;
		lines.insert(lines.end(), kOccludedLines.begin(), kOccludedLines.end());
	}
	if (hud_ && hud_.has<ui::UIElement>()) {
		hud_.get_mut<ui::UIElement>().visible = !paused;
	}
	if (pauseModal_ && pauseModal_.has<ui::Modal>()) {
		pauseModal_.get_mut<ui::Modal>().open = paused;
	}
}

void CubeScene::HandleInput(const flecs::world& world, const input::InputState& input) {
	// Toggle pause on Escape — input detection only; the pause menu is retained UI driven by Tick.
	if (input.keys[input::KeyCode::Escape].pressed) {
		if (world.has<scene::Paused>()) {
			world.remove<scene::Paused>();
		}
		else {
			world.add<scene::Paused>();
		}
	}
	auto& stress = world.get_mut<CubeStress>();
	for (const auto& [key, items] : kStressKeys) {
		if (input.keys[key].pressed) stress.items = items;
	}
	if (input.keys[input::KeyCode::U].pressed) stress.uncapped = !stress.uncapped;
}

void CubeScene::DrawUI(const flecs::world& world, const input::InputState&, ui::UIDrawList& list) {
	const auto& stress = world.get<CubeStress>();
	if (stress.items == 0 && !stress.uncapped) return;
	const auto& stats = world.get<render::RenderStats>();
	list.PushText(
		std::format(
			"Stress {} cubes   Frame {:.2f} ms   draw calls {}",
			stress.items,
			stress.frame_ms,
			stats.draw_calls
		),
		16.0F,
		14.0F,
		20.0F,
		core::colors::Title
	);
}

void CubeScene::Unload(flecs::world& world) {
	// One destruct tears down the whole demo tree (all entities are children of sceneRoot_).
	if (sceneRoot_) {
		sceneRoot_.destruct();
		sceneRoot_ = flecs::entity{};
	}
	if (uiRoot_) {
		uiRoot_.destruct();
		uiRoot_ = flecs::entity{};
	}
	// The stress cubes were children of sceneRoot_; only the uncapped Frame rate outlives the scene.
	stressRoot_ = flecs::entity{};
	if (appliedStress_.uncapped) SetFrameRateUncapped(world, false);
	appliedStress_ = {};
	// The runtime image has no path, so destroying the quad left it alive: it is this scene's to destroy.
	if (runtimeTexture_) {
		runtimeTexture_.destruct();
		runtimeTexture_ = flecs::entity{};
	}
	// hud_/pauseModal_ were children of uiRoot_ and are already destroyed; clear the stale handles.
	hud_ = flecs::entity{};
	pauseModal_ = flecs::entity{};
	settingsModal_ = flecs::entity{};

	// Clear pause state and reset game data when unloading the scene.
	world.remove<scene::Paused>();
	if (world.has<render::AmbientLight>()) {
		world.remove<render::AmbientLight>();
	}
	world.get_mut<GameData>().showDebugMenu = false;
}

} // namespace game
