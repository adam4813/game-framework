#include "engine/engine_context.hpp"

#include "engine/ai/ai.hpp"
#include "engine/animation/animation.hpp"
#include "engine/assets/assets.hpp"
#include "engine/audio/audio.hpp"
#include "engine/core/core.hpp"
#include "engine/debug/debug.hpp"
#include "engine/dialog/dialog.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/fixed_step/fixed_step.hpp"
#include "engine/font/font.hpp"
#include "engine/graph/graph.hpp"
#include "engine/input/input.hpp"
#include "engine/level/level.hpp"
#include "engine/noise/noise.hpp"
#include "engine/particles/particles.hpp"
#include "engine/pathfinding/pathfinding.hpp"
#include "engine/platform/headless_platform.hpp"
#include "engine/platform/platform.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/spatial/spatial.hpp"
#include "engine/tilemap/tilemap.hpp"
#include "engine/window/window.hpp"
#include "physics/physics.hpp"
#include "render/render.hpp"
#include "save/save.hpp"
#include "scene/scene.hpp"
#include "scripting/scripting.hpp"
#include "settings/settings.hpp"
#include "timer/timer.hpp"
#include "ui/ui.hpp"

#include <glm/glm.hpp>

namespace engine {

EngineContext::EngineContext(std::unique_ptr<window::Window> window, std::unique_ptr<platform::Platform> platform) :
		window_(window ? std::move(window) : std::make_unique<window::Window>()),
		platform_(platform ? std::move(platform) : std::make_unique<platform::HeadlessPlatform>()) {
	world_.component<window::WindowRef>();
	world_.component<platform::PlatformRef>();
	world_.component<EngineContextRef>();
	world_.component<ecs::RngState>();
	world_.set<window::WindowRef>({window_.get()});
	world_.set<platform::PlatformRef>({platform_.get()});
	world_.set<EngineContextRef>({this});
	world_.set<ecs::RngState>({});
	// Registered up front because Log looks it up from systems, even on a world never given a logger.
	world_.component<ecs::WorldLogger>();
	// Registered before any module tags a system with them (InputPoll, the physics step, TransformPropagation).
	world_.component<ecs::FixedStep>();
	world_.component<ecs::FrameSample>();
	world_.component<ecs::Pausable>();
	world_.component<scene::GameScene>();
	world_.component<scene::MenuScene>();

	// ── Required modules ─────────────────────────────────────────────────────────────────────
	// These are always imported; they form the foundation all other systems build on.

	// Level and scripting must come first — other modules register level loaders or script components.
	world_.import<level::LevelModule>();
	scripting::ScriptingModule::Import<scripting::angelscript::AngelScriptBackend>(world_);
	world_.import<core::CoreModule>();
	world_.import<window::WindowModule>(); // before assets: AssetRoot comes from it
	world_.import<spatial::SpatialModule>();
	world_.import<scene::SceneManagementModule>();
	world_.import<assets::AssetModule>();
	world_.import<font::FontModule>(); // after assets: fonts are Assets
	world_.import<audio::AudioModule>();
	world_.import<input::InputModule>();
	world_.import<fixed_step::FixedStepModule>(); // after scene and input: it runs their systems each Frame
	world_.import<animation::AnimationModule>();  // before render: the skinned-mesh renderer queries its components
	world_.import<render::RenderModule>();
	world_.import<ui::UIModule>();
	world_.import<timer::TimerModule>();
	world_.import<profiling::ProfilerModule>();
	world_.import<debug::DebugUiModule>(); // after SceneManagementModule: OnDebugUI follows OnUIFlush

	// ── Optional modules ─────────────────────────────────────────────────────────────────────
	// Register but do not import. Call GetModuleRegistry().Import(world, {...}) in GameModule
	// (or ImportAll to get everything). Entries import their own dependencies first.

	moduleRegistry_.Register("graph", [](flecs::world& w) { w.import<graph::GraphModule>(); });
	moduleRegistry_.Register("dialog", [](flecs::world& w) {
		w.import<graph::GraphModule>(); // dialog trees are graph node entities
		w.import<dialog::DialogModule>();
	});
	moduleRegistry_.Register("ai", [](flecs::world& w) {
		w.import<graph::GraphModule>(); // ai depends on graph
		w.import<ai::AIModule>();
	});
	moduleRegistry_.Register("physics", [](flecs::world& w) {
		w.import<physics::PhysicsModule>();
		w.import<physics::jolt::JoltModule>();
	});
	moduleRegistry_.Register("noise", [](flecs::world& w) {
		w.import<noise::NoiseModule>();
		w.import<noise::builtin::BuiltinNoiseModule>();
	});
	moduleRegistry_.Register("pathfinding", [](flecs::world& w) { w.import<pathfinding::PathfindingModule>(); });
	moduleRegistry_.Register("save", [](flecs::world& w) { w.import<save::SaveModule>(); });
	moduleRegistry_.Register("tilemap", [](flecs::world& w) {
		w.import<pathfinding::PathfindingModule>(); // tilemap nav adapter depends on pathfinding
		w.import<tilemap::TilemapModule>();
	});
	moduleRegistry_.Register("particles", [](flecs::world& w) { w.import<particles::ParticlesModule>(); });
	moduleRegistry_.Register("settings", [](flecs::world& w) { w.import<settings::SettingsModule>(); });

	// Load the per-module profiling filter.
	profiling::LoadModuleFilter(window_->AssetDirectory() + "/config/profiling.json");
}

EngineContext::~EngineContext() {
	// The audio thread reads a SynthSource a scene may own, and the world frees its scenes and its audio backend in no
	// set order.
	audio::StopSynth(world_);
}

void EngineContext::SetRenderer(std::unique_ptr<render::Renderer> renderer) {
	renderer_ = std::move(renderer);
	world_.set<render::RendererRef>({renderer_.get()});
}

} // namespace engine
