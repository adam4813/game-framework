#pragma once

#include <string_view>

#include <flecs.h>

#include "settings_components.hpp"

namespace engine::settings {

// Reads the settings from save slot `slot` (remembered in SettingsConfig for later saves) and applies them: sound
// effect volume to every loaded sound, fullscreen to the window. A missing slot gives the defaults; an unreadable one
// gives the defaults and a warning, and a field of the wrong type keeps its default. Never throws. Call once at
// startup, after the Platform is ready.
void LoadSettings(const flecs::world& world, std::string_view slot);

// Applies `settings` (the sound-effect volume reaches every loaded sound through the asset cache) and saves.
void SetAudioSettings(const flecs::world& world, const AudioSettings& settings);

// Applies `settings` (fullscreen on the window) and saves.
void SetDisplaySettings(const flecs::world& world, const DisplaySettings& settings);

// The music channel's gain: the volume, or 0 while muted.
[[nodiscard]] float MusicGain(const AudioSettings& settings);

// The sound-effect channel's gain: the volume, or 0 while muted.
[[nodiscard]] float SfxGain(const AudioSettings& settings);

} // namespace engine::settings
