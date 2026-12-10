#include "debug_ui_backend.hpp"

#include <utility>

namespace engine::debug {

void SetBackend(const flecs::world& world, std::unique_ptr<IDebugUiBackend> backend) {
	if (!backend) {
		backend = std::make_unique<IDebugUiBackend>(); // keeps the singleton's promise: never null
	}
	world.component<DebugUiSingleton>();
	world.set<DebugUiSingleton>({std::move(backend)});
}

IDebugUiBackend& GetDebugUi(const flecs::world& world) { return *world.get<DebugUiSingleton>().backend; }

} // namespace engine::debug
