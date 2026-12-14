#include "scripting_module.hpp"

#include "core_type_scripts.hpp"
#include "script_component.hpp"

#include <spdlog/spdlog.h>

#include <nlohmann/json.hpp>

#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"

namespace engine::scripting {

namespace {

IScriptBackend* GetBackend(const flecs::world& world) {
	if (!world.c_ptr() || ecs_is_fini(world.c_ptr()) || !ecs::HasSingleton<ScriptBackendSingleton>(world)) {
		return nullptr;
	}
	return world.get_mut<ScriptBackendSingleton>().backend.get();
}

// Records that a script threw in `entry` (the backend has logged the exception), so no system
// calls it again. A script that throws every frame would otherwise log at frame rate forever.
void DisableThrownScript(const flecs::world& world, const flecs::entity host, ScriptComponent& sc, const char* entry) {
	sc.error = ScriptError::RuntimeError;
	sc.instance.SetRunsOnDestroy(false);
	const std::string label = !sc.source_path.empty() ? sc.source_path : std::string{host.name().c_str()};
	sc.error_message = "Script '" + label + "' threw in " + entry + "; disabled";
	ecs::Log(world).error("[ScriptingModule] {}", sc.error_message);
}

// The script entry point a tick phase calls, as scripts spell it.
const char* EntryPointName(const ScriptTickPhase phase) {
	switch (phase) {
	case ScriptTickPhase::Pre: return "PreTick";
	case ScriptTickPhase::On: return "Tick";
	case ScriptTickPhase::Post: return "PostTick";
	}
	return "Tick";
}

// Runs one phase of a live script in `world`, initializing it first in the Pre phase: the real world applies the
// script's changes at once, a stage queues them. The ScriptComponent sits on a child of the host; the instance was
// bound to the host when it was created.
void TickScript(
	const flecs::world& world,
	const flecs::iter& it,
	const size_t i,
	ScriptComponent& sc,
	const ScriptTickPhase phase
) {
	if (!sc.instance || sc.error != ScriptError::None) {
		return;
	}
	const flecs::entity host{world, it.entity(i).parent().id()};
	if (!sc.initialized) {
		if (phase != ScriptTickPhase::Pre) {
			return;
		}
		sc.initialized = true;
		if (!sc.instance->OnInit(world)) {
			DisableThrownScript(world, host, sc, "OnInit");
			return;
		}
		sc.instance.SetRunsOnDestroy(true);
	}
	if (!sc.instance->Tick(world, it.delta_time(), phase)) {
		DisableThrownScript(world, host, sc, EntryPointName(phase));
	}
}

// Destroys every instance a ScriptComponent no longer owns: the one a `set` displaced and, when the component is being
// replaced in place or removed, the current one. A script that threw is not called again, teardown included.
void TearDownInstances(
	const flecs::world& world,
	IScriptBackend& backend,
	ScriptComponent& sc,
	const bool include_current
) {
	if (include_current) {
		sc.instance.Retire();
	}
	const ScriptInstanceSlot::Retired old = sc.instance.TakeRetired();
	if (old.instance) {
		if (old.runs_on_destroy) {
			old.instance->OnDestroy(world);
		}
		backend.DestroyInstance(old.instance);
	}
}

} // namespace

ScriptingModule::ScriptingModule(flecs::world& world) {
	ecs::RegisterPipelineTags(world); // a bare world has none
	{
		IScriptBackend* backend = GetBackend(world);
		if (!backend) {
			ecs::Log(world).error(
				"[ScriptingModule] No ScriptBackendSingleton found. Use ScriptingModule::Import<TBackend>()."
			);
			return;
		}

		if (!backend->Init(world)) {
			ecs::Log(world).error("[ScriptingModule] Backend Init() failed");
			return;
		}
	}

	// Before any other module binds a type: their signatures and constants name vec3, Rgba and the like.
	world.import<core::CoreModule>();
	RegisterCoreTypesForScripts(world);

	// IMPORTANT: ScriptComponent is intentionally NOT registered with
	// RegisterComponentForScripts. PreTick and Tick change the real world at once (immediate systems),
	// so if a script could call RemoveScriptComponent() on itself it would create a use-after-free
	// hazard inside the ScriptPreTick/ScriptOnTick iteration. Script lifecycle is managed
	// exclusively by the C++ scripting module — scripts must not add, remove, or inspect it.
	world.component<ScriptComponent>()
		.on_set([](const flecs::entity entity, ScriptComponent& sc) {
			const flecs::world w = entity.world();
			IScriptBackend* backend = GetBackend(w);
			if (!backend) {
				return;
			}

			// Replace, not stack: the previous script (displaced by `set`, or still current after `modified`) goes
			// first, and the new one starts from a clean slate.
			TearDownInstances(w, *backend, sc, true);
			sc.initialized = false;
			sc.error = ScriptError::None;
			sc.error_message.clear();

			// The ScriptComponent sits on a child of the host; the script is bound to the host (its `self`).
			const flecs::entity host = entity.parent();

			if (!sc.source_path.empty()) {
				const std::string file = core::ResolvePath(w.get<core::AssetRoot>(), sc.source_path);
				sc.instance.Reset(backend->CreateInstanceFromFile(file, host));
				if (!sc.instance) {
					sc.error = ScriptError::CompileFailed;
					sc.error_message = "Failed to compile script from file '" + file + "'";
					ecs::Log(w).error("[ScriptingModule] {}", sc.error_message);
				}
			}
			else if (!sc.inline_source.empty()) {
				const std::string module_name = host.name() ? std::string{host.name()} : std::to_string(host.id());
				sc.instance.Reset(backend->CreateInstanceFromSource(module_name, sc.inline_source, host));
				if (!sc.instance) {
					sc.error = ScriptError::CompileFailed;
					sc.error_message = "Failed to compile inline script on entity '"
									   + std::string(host.name() ? host.name() : "")
									   + "'";
					ecs::Log(w).error("[ScriptingModule] {}", sc.error_message);
				}
			}
			else {
				ecs::Log(w).warn(
					"[ScriptingModule] ScriptComponent set on '{}' with no source_path or inline_source",
					host.name() ? host.name() : "(unnamed)"
				);
			}
		})
		.on_remove([](const flecs::entity entity, ScriptComponent& sc) {
			IScriptBackend* backend = GetBackend(entity.world());
			if (!backend) {
				return;
			}
			TearDownInstances(entity.world(), *backend, sc, true);
			sc.initialized = false;
		});
	world.component<ScriptTraversal>();

	// === Level loader ===
	level::RegisterComponentLoader(world, "script", [](const flecs::entity e, const nlohmann::json& j) {
		e.set<ScriptComponent>({.source_path = j.value("source", std::string{})});
	});

	// RegisterObservers(world);
	RegisterSystems(world);

	ecs::Log(world).info("[ScriptingModule] Initialized");
}

void ScriptingModule::RegisterSystems(const flecs::world& world) {
	std::ignore = world.system<ScriptComponent>("ScriptPreTick")
					  .kind(flecs::PreUpdate)
					  .immediate()
					  .each([](const flecs::iter& it, const size_t i, ScriptComponent& sc) {
						  TickScript(it.world(), it, i, sc, ScriptTickPhase::Pre);
					  })
					  .add<ecs::Pausable>();

	std::ignore = world.system<ScriptComponent>("ScriptOnTick")
					  .kind(flecs::OnUpdate)
					  .immediate()
					  .each([](const flecs::iter& it, const size_t i, ScriptComponent& sc) {
						  TickScript(it.world(), it, i, sc, ScriptTickPhase::On);
					  })
					  .add<ecs::Pausable>();

	// PostTick is the reactive phase: it runs on the stage, so the changes a script makes there
	// apply at the next merge rather than at once (unlike PreTick and Tick).
	std::ignore = world.system<ScriptComponent>("ScriptPostTick")
					  .kind(flecs::PostUpdate)
					  .each([](const flecs::iter& it, const size_t i, ScriptComponent& sc) {
						  TickScript(it.stage(), it, i, sc, ScriptTickPhase::Post);
					  })
					  .add<ecs::Pausable>();
}

} // namespace engine::scripting
