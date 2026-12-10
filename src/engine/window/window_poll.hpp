#pragma once

#include <flecs.h>

namespace engine::platform {
class DebugUi;
} // namespace engine::platform

namespace engine::window {

// Opens a Frame, before its systems run: the world's Window applies WindowSettings and is polled, FrameClock,
// WindowState and the InputSample take what it found, then an event is raised for each change (window_components.hpp).
// App::Tick calls it; a headless loop that drives RunFrame itself doesn't need to.
void PollWindow(const flecs::world& world, platform::DebugUi& debug_ui);

} // namespace engine::window
