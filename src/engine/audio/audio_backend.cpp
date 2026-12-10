#include "audio_backend.hpp"

#include <utility>

namespace engine::audio {

void SetBackend(const flecs::world& world, std::unique_ptr<IAudioBackend> backend) {
	if (!backend) {
		backend = std::make_unique<IAudioBackend>(); // keeps the singleton's promise: never null
	}
	world.component<AudioBackendSingleton>();
	world.set<AudioBackendSingleton>({std::move(backend)});
}

} // namespace engine::audio
