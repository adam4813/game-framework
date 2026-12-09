#include "save_slots.hpp"

#include "engine/ecs/ecs.hpp"
#include "save_backend.hpp"

namespace engine::save {

namespace {

// The world's backend, or null for a world without the save module.
ISaveBackend* Backend(const flecs::world& world) {
	if (!ecs::HasSingleton<SaveBackendSingleton>(world)) {
		return nullptr;
	}
	return world.get<SaveBackendSingleton>().backend.get();
}

} // namespace

void Write(const flecs::world& world, const std::string_view name, const std::string_view data) {
	if (auto* backend = Backend(world); backend != nullptr && IsValidSaveName(name)) {
		backend->Write(name, data);
	}
}

std::string Read(const flecs::world& world, const std::string_view name) {
	const auto* backend = Backend(world);
	return backend != nullptr && IsValidSaveName(name) ? backend->Read(name) : std::string{};
}

bool Has(const flecs::world& world, const std::string_view name) {
	const auto* backend = Backend(world);
	return backend != nullptr && IsValidSaveName(name) && backend->Has(name);
}

void Delete(const flecs::world& world, const std::string_view name) {
	if (auto* backend = Backend(world); backend != nullptr && IsValidSaveName(name)) {
		backend->Delete(name);
	}
}

std::vector<std::string> List(const flecs::world& world) {
	const auto* backend = Backend(world);
	return backend != nullptr ? backend->List() : std::vector<std::string>{};
}

} // namespace engine::save
