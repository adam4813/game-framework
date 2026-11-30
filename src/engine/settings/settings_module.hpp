#pragma once

#include <flecs.h>

namespace engine::settings {

// Flecs module: player settings (audio volume, mutes, fullscreen), persisted through a save slot. Registers the
// reflected AudioSettings / DisplaySettings / SettingsConfig singletons at their defaults and the ApplyMusicSettings
// system. Optional: import it through the module registry ("settings"), then call LoadSettings at startup.
class SettingsModule {
public:
	explicit SettingsModule(const flecs::world& world);
};

} // namespace engine::settings
