#pragma once

#include <flecs.h>

namespace engine::audio {

// Flecs module: plays the sound and music Assets that SoundEffect and Music entities name, through the world's
// IAudioBackend. Installs the null backend when none was set before import.
class AudioModule {
public:
	explicit AudioModule(const flecs::world& world);
};

} // namespace engine::audio
