#include "scene_module.hpp"

#include <vector>

#include <spdlog/spdlog.h>

#include <flecs.h>

#include "engine/ecs/ecs.hpp"
#include "engine/input/input.hpp"
#include "engine/scripting/scripting.hpp"
#include "engine/ui/ui.hpp"
#include "scene-base.hpp"
#include "scene_components.hpp"

namespace engine::scene {

SceneManagementModule::SceneManagementModule(const flecs::world& world) {
	world.component<SceneComponent>();
	world.component<GameScene>();
	world.component<MenuScene>();
	// Single-active is enforced procedurally in ActivateScene.
	world.component<Active>();
	world.component<Paused>();

	// PauseScene() / ResumeScene() — scene control from scripts.
	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "PauseScene", .return_type = scripting::ScriptValueType::MakeVoid(), .params = {}},
		[](scripting::ScriptCallContext&, const flecs::world& w) { w.add<Paused>(); }
	);

	scripting::RegisterGlobalFunctionForScripts(
		world,
		{.name = "ResumeScene", .return_type = scripting::ScriptValueType::MakeVoid(), .params = {}},
		[](scripting::ScriptCallContext&, const flecs::world& w) { w.remove<Paused>(); }
	);

	// Register mode/filter tags. Identity tags are defined and registered by each concrete scene.
	world.component<GameScene>();
	world.component<MenuScene>();

	// OnUI runs after all flecs::OnStore systems — 2D overlays always composite on top of 3D. OnUIFlush follows it, so
	// the 2D list is drawn once everything in OnUI has pushed onto it.
	world.component<ecs::OnUI>().add(flecs::Phase).add(flecs::DependsOn, flecs::OnStore);
	world.component<ecs::OnUIFlush>().add(flecs::Phase).add(flecs::DependsOn, world.component<ecs::OnUI>());

	RegisterSceneObservers(world);
	RegisterSceneSystems(world);
}

void SceneManagementModule::RegisterSceneObservers(const flecs::world& world) {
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
					instance->Load(world);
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

	// Pausing is event-driven: adding/removing the Paused tag on the world swaps the active
	// scene's pipeline. The paused pipeline excludes engine::ecs::Pausable systems, so the
	// simulation halts while input, rendering, audio and the pause menu keep running.
	const auto active_scenes = world.query_builder<const SceneComponent>().with<Active>().build();
	world.observer<Paused>("OnPauseStateChanged")
		.event(flecs::OnAdd)
		.event(flecs::OnRemove)
		.each([active_scenes](const flecs::iter& it, size_t, Paused) {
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

void SceneManagementModule::RegisterSceneSystems(const flecs::world& world) {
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
			if (!scene_comp.instance || !ecs::HasSingleton<ui::UIDrawList>(world)) {
				return;
			}
			auto& list = world.get_mut<ui::UIDrawList>();
			list.SetLayer(ui::kSceneOverlayLayer);
			scene_comp.instance->DrawUI(world, input, list);
		});
}

} // namespace engine::scene
