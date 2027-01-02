#include "engine/engine_context.hpp"

#include "engine/ai/ai.hpp"
#include "engine/animation/animation.hpp"
#include "engine/assets/assets.hpp"
#include "engine/audio/audio.hpp"
#include "engine/core/core.hpp"
#include "engine/debug/debug.hpp"
#include "engine/dev_panels/dev_panels.hpp"
#include "engine/dialog/dialog.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/fixed_step/fixed_step.hpp"
#include "engine/font/font.hpp"
#include "engine/graph/graph.hpp"
#include "engine/input/input.hpp"
#include "engine/level/level.hpp"
#include "engine/networking/networking.hpp"
#include "engine/noise/noise.hpp"
#include "engine/particles/particles.hpp"
#include "engine/pathfinding/pathfinding.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/spatial/spatial.hpp"
#include "engine/tilemap/tilemap.hpp"
#include "engine/window/window.hpp"
#include "physics/jolt/jolt_module.hpp"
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

EngineContext::EngineContext(std::unique_ptr<window::IWindow> window) :
		window_(window ? std::move(window) : std::make_unique<window::IWindow>()) {
	world_.component<window::WindowRef>();
	world_.component<EngineContextRef>();
	world_.component<ecs::RngState>();
	world_.set<window::WindowRef>({window_.get()});
	world_.set<EngineContextRef>({this});
	world_.set<ecs::RngState>({});
	// Registered up front because Log looks it up from systems, even on a world never given a logger.
	world_.component<ecs::WorldLogger>();
	// Registered before any module tags a system with them (InputPoll, the physics step, TransformPropagation).
	ecs::RegisterPipelineTags(world_);

	// ── Required modules ─────────────────────────────────────────────────────────────────────
	// These are always imported; they form the foundation all other systems build on.

	// Core, level and scripting must come first — the rest use core's types and register level loaders and script
	// components.
	world_.import<core::CoreModule>();
	world_.import<level::LevelModule>();
	scripting::ScriptingModule::Import<scripting::angelscript::AngelScriptBackend>(world_);
	world_.import<window::WindowModule>(); // before assets: it sets the AssetRoot
	world_.import<spatial::SpatialModule>();
	world_.import<scene::SceneModule>();
	world_.import<assets::AssetsModule>();
	world_.import<font::FontModule>(); // after assets: fonts are Assets
	world_.import<audio::AudioModule>();
	world_.import<input::InputModule>();
	world_.import<fixed_step::FixedStepModule>(); // after scene and input: it runs their systems each Frame
	world_.import<animation::AnimationModule>();  // before render: the skinned-mesh renderer queries its components
	world_.import<render::RenderModule>();
	world_.import<ui::UIModule>();
	world_.import<timer::TimerModule>();
	world_.import<profiling::ProfilingModule>();
	world_.import<debug::DebugModule>(); // after SceneModule: OnDebugUI follows OnUIFlush
	world_.import<dev_panels::DevPanelsModule>();

	// ── Optional modules ─────────────────────────────────────────────────────────────────────
	// Register but do not import. Call GetModuleRegistry().Import(world, {...}) in GameModule
	// (or ImportAll to get everything). Entries import their own dependencies first.

	// Every entry imports the data-layer foundation first (the order the required modules above use). The optional
	// modules reflect and read what it registers, and an entry imported alone into a bare world has nothing else that does.
	const auto registerOptional = [this](std::string name, core::ModuleRegistry::ImportFn import_fn) {
		moduleRegistry_.Register(std::move(name), [import_fn = std::move(import_fn)](flecs::world& w) {
			w.import<core::CoreModule>();
			w.import<level::LevelModule>();
			scripting::ScriptingModule::Import<scripting::angelscript::AngelScriptBackend>(w);
			w.import<spatial::SpatialModule>();
			w.import<scene::SceneModule>();
			import_fn(w);
		});
	};

	registerOptional("networking", [](flecs::world& w) { w.import<networking::NetworkingModule>(); });
	registerOptional("graph", [](flecs::world& w) { w.import<graph::GraphModule>(); });
	registerOptional("dialog", [](flecs::world& w) {
		w.import<graph::GraphModule>(); // dialog trees are graph node entities
		w.import<dialog::DialogModule>();
	});
	registerOptional("ai", [](flecs::world& w) {
		w.import<graph::GraphModule>(); // ai depends on graph
		w.import<ai::AIModule>();
	});
	registerOptional("physics", [](flecs::world& w) {
		w.import<physics::PhysicsModule>();
		w.import<physics::jolt::JoltModule>();
	});
	registerOptional("noise", [](flecs::world& w) {
		w.import<noise::NoiseModule>();
		w.import<noise::builtin::BuiltinNoiseModule>();
	});
	registerOptional("pathfinding", [](flecs::world& w) { w.import<pathfinding::PathfindingModule>(); });
	registerOptional("save", [](flecs::world& w) { w.import<save::SaveModule>(); });
	registerOptional("tilemap", [](flecs::world& w) {
		w.import<pathfinding::PathfindingModule>(); // tilemap nav adapter depends on pathfinding
		w.import<tilemap::TilemapModule>();
	});
	registerOptional("particles", [](flecs::world& w) { w.import<particles::ParticlesModule>(); });
	registerOptional("settings", [](flecs::world& w) { w.import<settings::SettingsModule>(); });

	// Load the per-module profiling filter.
	profiling::LoadModuleFilter(window_->AssetDirectory() + "/config/profiling.json");
}

EngineContext::~EngineContext() {
	// The audio thread reads a ISynthSource a scene may own, and the world frees its scenes and its audio backend in no
	// set order.
	audio::StopSynth(world_);
	if (ecs::HasSingleton<core::StopSteps>(world_)) {
		const std::vector<core::StopStep> steps = world_.get<core::StopSteps>().steps;
		for (const core::StopStep& step : steps) {
			if (step.beforeTeardown) {
				step.beforeTeardown(world_);
			}
		}
	}
}

void EngineContext::SetRenderer(std::unique_ptr<render::IRenderer> renderer) {
	renderer_ = std::move(renderer);
	world_.set<render::RendererRef>({renderer_.get()});
}

} // namespace engine
