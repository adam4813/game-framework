#pragma once

#include <flecs.h>

// The player's settings, kept in save slots between sessions: music and sound-effect volume, each with a mute, and
// fullscreen.
namespace crabnado {

// Singleton: the audio settings. Volumes are 0..1 and scale every track's and sound's own level.
struct AudioSettings {
	float music_volume{1.0F};
	float sfx_volume{1.0F};
	bool music_muted{false};
	bool sfx_muted{false};
};

// Singleton: the display settings.
struct DisplaySettings {
	bool fullscreen{false};
};

// Registers the components, loads the saved settings (defaults when there are none) and applies them to the engine's
// audio mix and the window. Needs the save module.
void RegisterSettings(const flecs::world& world);

// Replaces the settings, applies them to the engine's audio mix and saves them.
void SetAudioSettings(const flecs::world& world, const AudioSettings& settings);

// Replaces the display settings, applies them to the window and saves them.
void SetDisplaySettings(const flecs::world& world, const DisplaySettings& settings);

} // namespace crabnado
