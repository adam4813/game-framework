#include "scene_module.hpp"

#include <cstdint>
#include <unordered_set>
#include <vector>

#include <spdlog/spdlog.h>

#include <flecs.h>

#include "engine/draw2d/draw2d.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/input/input.hpp"
#include "engine/scripting/scripting.hpp"
#include "scene_base.hpp"
#include "scene_components.hpp"

namespace engine::scene {

namespace {

// Runs Load and marks every entity it left behind as part of the Level, in a world that has the tag. Flecs can't tag
// entities as they are made, so this compares what is alive before and after.
void LoadAsLevel(SceneBase& scene, flecs::world& world) {
	if (!ecs::IsRegistered<ecs::LevelEntity>(world)) {
		scene.Load(world);
		return;
	}
	const ecs_entities_t before = ecs_get_entities(world.c_ptr());
	const std::unordered_set<flecs::entity_t> existing(before.ids, before.ids + before.alive_count);
	scene.Load(world);
	const ecs_entities_t after = ecs_get_entities(world.c_ptr());
	std::vector<flecs::entity_t> made; // collected first: adding may move the array
	for (int32_t i = 0; i < after.alive_count; ++i) {
		if (!existing.contains(after.ids[i])) {
			made.push_back(after.ids[i]);
		}
	}
	for (const flecs::entity_t id : made) {
		const flecs::entity entity = world.entity(id);
		// What Load registers or defines isn't something placed in the Level.
		if (entity.has(flecs::System)
			|| entity.has(flecs::Observer)
			|| entity.has<flecs::Component>()
			|| entity.has(flecs::Prefab)) {
			continue;
		}
		entity.add<ecs::LevelEntity>();
	}
}

} // namespace

SceneModule::SceneModule(const flecs::world& world) {
	ecs::RegisterPipelineTags(world);
	world.component<SceneComponent>();
	// Single-active is enforced procedurally in ActivateScene.
	world.component<Active>();

	// PauseScene() / ResumeScene() — scene control from scripts.
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "PauseScene", .return_type = scripting::ScriptValueType::MakeVoid(), .params = {}},
		[](scripting::IScriptCallContext&, const flecs::world& w) { w.add<ecs::Paused>(); }
	);

	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "ResumeScene", .return_type = scripting::ScriptValueType::MakeVoid(), .params = {}},
		[](scripting::IScriptCallContext&, const flecs::world& w) { w.remove<ecs::Paused>(); }
	);

	// OnUI runs after all flecs::OnStore systems — 2D overlays always composite on top of 3D. OnUIFlush follows it, so
	// the 2D list is drawn once everything in OnUI has pushed onto it.
	world.component<ecs::OnUI>().add(flecs::Phase).add(flecs::DependsOn, flecs::OnStore);
	world.component<ecs::OnUIFlush>().add(flecs::Phase).add(flecs::DependsOn, world.component<ecs::OnUI>());

	RegisterSceneObservers(world);
	RegisterSceneSystems(world);
}

void SceneModule::RegisterSceneObservers(const flecs::world& world) {
	world.observer<SceneComponent>("OnSceneComponentAdded")
		.event(flecs::OnSet)
		.each([](const flecs::iter& it, const size_t, const SceneComponent& scene_comp) {
			if (scene_comp.instance) {
				scene_comp.instance->InitializePipeline(it.world()); // a stage can't create a pipeline
			}
		});

	world.observer<Active>("OnSceneActivate")
		.event(flecs::OnAdd)
		.with<SceneComponent>()
		.each([](const flecs::iter& it, const size_t i, Active) {
			if (const auto entity = it.entity(i); entity.has<SceneComponent>()) {
				if (auto& [instance] = entity.get<SceneComponent>(); instance) {
					// Load gets the real world, not the stage, so its changes apply at once and a scene reads
					// back what it just created (lookups, get_mut on a freshly loaded entity). The world is
					// writable here: adding Active from a system queues, so this runs outside progress() or at a
					// merge. Observers that read component data must therefore react to OnSet, not OnAdd, since an
					// immediate set<T> fires OnAdd before the value lands.
					//
					// Load runs at the root scope. A Game activates its first scene in its module constructor, where
					// the module is the scope, and a root made there would be filed under the module entity. Closing
					// the world deletes the module's subtree, and the Unload that deactivation fires on the way
					// destroys that root a second time, mid-delete, which crashed (#316).
					flecs::world world = it.world();
					world.set_pipeline(instance->GetPipeline());
					const flecs::entity scope = world.set_scope(flecs::entity{});
					LoadAsLevel(*instance, world);
					world.set_scope(scope);
				}
			}
		});

	world.observer<Active>("OnSceneDeactivate")
		.event(flecs::OnRemove)
		.with<SceneComponent>()
		.each([](const flecs::iter& it, const size_t i, Active) {
			auto it_world = it.stage();
			if (const auto entity = it.entity(i); entity.has<SceneComponent>()) {
				if (const auto& [instance] = entity.get<SceneComponent>(); instance) {
					instance->Unload(it_world);
				}
			}
		});

	// Pausing is event-driven: adding/removing the ecs::Paused tag on the world swaps the active
	// scene's pipeline. The paused pipeline excludes engine::ecs::Pausable systems, so the
	// simulation halts while input, rendering, audio and the pause menu keep running.
	const auto active_scenes = world.query_builder<const SceneComponent>().with<Active>().build();
	world.observer<ecs::Paused>("OnPauseStateChanged")
		.event(flecs::OnAdd)
		.event(flecs::OnRemove)
		.each([active_scenes](const flecs::iter& it, size_t, ecs::Paused) {
			const bool paused = it.event() == flecs::OnAdd;
			const auto world = it.world(); // a stage can't set the pipeline
			active_scenes.each([&](const flecs::entity&, const SceneComponent& scene_comp) {
				if (scene_comp.instance) {
					world.set_pipeline(
						paused ? scene_comp.instance->GetPausedPipeline() : scene_comp.instance->GetPipeline()
					);
				}
			});
		});
}

void SceneModule::RegisterSceneSystems(const flecs::world& world) {
	// System to tick the active scene
	world.system<SceneComponent>("ActiveSceneTick")
		.with<Active>()
		.kind(flecs::OnUpdate)
		.each([](const flecs::iter& it, size_t, const SceneComponent& scene_comp) {
			if (scene_comp.instance) {
				scene_comp.instance->Tick(it.stage(), it.delta_time());
			}
		});

	// System to handle input for the active scene. EngineContext imports InputModule after this one, so register the
	// singleton these systems read; InputModule sets it and adds its reflection.
	world.component<input::InputState>();
	world.system<SceneComponent, const input::InputState>("ActiveSceneInput")
		.term_at<input::InputState>()
		.src<input::InputState>()
		.with<Active>()
		.kind(flecs::OnUpdate)
		.each([](const flecs::iter& it, size_t, const SceneComponent& scene_comp, const input::InputState& input) {
			if (scene_comp.instance) {
				scene_comp.instance->HandleInput(it.stage(), input);
			}
		});

	// System to draw debug UI for the active scene
	world.system<const SceneComponent>("ActiveSceneDebugUI")
		.with<Active>()
		.kind<ecs::OnUI>()
		.each([](const flecs::iter&, size_t, const SceneComponent& scene_comp) {
			if (scene_comp.instance) {
				scene_comp.instance->DrawDebugUI();
			}
		});

	// System that lets the active scene push its 2D overlay onto the 2D list, at the scene overlay layer (under every
	// UI element). Runs in OnUI, before the list is drawn in OnUIFlush. A world with no UI module has no list.
	world.system<SceneComponent, const input::InputState>("ActiveSceneUI")
		.term_at<input::InputState>()
		.src<input::InputState>()
		.with<Active>()
		.kind<ecs::OnUI>()
		.each([](const flecs::iter& it, size_t, const SceneComponent& scene_comp, const input::InputState& input) {
			const flecs::world world = it.stage();
			if (!scene_comp.instance || !ecs::HasSingleton<draw2d::DrawList>(world)) {
				return;
			}
			auto& list = world.get_mut<draw2d::DrawList>();
			list.SetLayer(draw2d::kSceneOverlayLayer);
			scene_comp.instance->DrawUI(world, input, list);
		});
}

} // namespace engine::scene
