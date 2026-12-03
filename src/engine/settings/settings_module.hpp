#pragma once

#include <flecs.h>

namespace engine::settings {

// Flecs module: player settings persisted through a save slot, as registered sections (RegisterSettings). Registers the
// SettingsRegistry singleton and the "audio" section (AudioSettings). Optional: import it through the module registry
// ("settings"), register a game's own sections, then call LoadSettings at startup.
class SettingsModule {
public:
	explicit SettingsModule(const flecs::world& world);
};

} // namespace engine::settings
