#pragma once

#include <flecs.h>

namespace game {

// Singleton, settings section "display": a game-registered section beside the engine's "audio" one. The settings modal
// lists it with no further code, and the slot saves it.
struct DisplaySettings {
	bool fullscreen{false};
};

// Reflects DisplaySettings and registers it as the "display" settings section, applied to the window's fullscreen.
void RegisterDisplaySettings(const flecs::world& world);

} // namespace game
