#include "save_module.hpp"

#include <flecs.h>

#include "engine/ecs/ecs.hpp"
#include "save_backend.hpp"
#include "save_registry.hpp"

namespace engine::save {

SaveModule::SaveModule(const flecs::world& world) {
	// The registry carries std::function bindings, so it is not reflected for the Explorer; it is a
	// plain owned singleton the game mutates during setup.
	world.component<SaveRegistry>();
	world.set<SaveRegistry>({});

	// No backend set before import (RunApp sets the build's): the world saves nowhere.
	if (!ecs::HasSingleton<SaveBackendSingleton>(world)) {
		SetBackend(world, nullptr); // registers the singleton and installs the null adapter
	}

	ecs::Log(world).info("[SaveModule] Registered save registry");
}

} // namespace engine::save
