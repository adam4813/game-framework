#pragma once

#include <flecs.h>

namespace engine::debug {

// Owns the debug UI (IDebugUiBackend, debug_ui_backend.hpp), the null adapter unless one is set:
//   - registers the ecs::OnDebugUI phase (after ecs::OnUIFlush, where the 2D list is drawn)
//   - DebugUiReportCapture (PreFrame, FrameSample) — tells input what the debug UI captured (input::DebugUiCapture)
//
// The engine's panels are in the dev_panels module. Game panels are plain systems that call GetDebugUi(world)'s widgets,
// usually in OnUpdate.
class DebugUiModule {
public:
	explicit DebugUiModule(flecs::world& world);
};

} // namespace engine::debug
