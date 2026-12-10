#include "save_backend.hpp"

#include <utility>

namespace engine::save {

bool IsValidSaveName(const std::string_view name) {
	return !name.empty()
		   && name.find('/') == std::string_view::npos
		   && name.find('\\') == std::string_view::npos
		   && name.find("..") == std::string_view::npos;
}

void SetBackend(const flecs::world& world, std::unique_ptr<ISaveBackend> backend) {
	if (!backend) {
		backend = std::make_unique<ISaveBackend>(); // keeps the singleton's promise: never null
	}
	world.component<SaveBackendSingleton>();
	world.set<SaveBackendSingleton>({std::move(backend)});
}

} // namespace engine::save
