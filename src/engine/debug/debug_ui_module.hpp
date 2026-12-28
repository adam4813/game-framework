#pragma once

#include <flecs.h>

namespace engine::debug {

// Owns the debug UI (IDebugUiBackend, debug_ui_backend.hpp), the null adapter unless one is set, and hosts it in the
// pipeline:
//   - registers the ecs::OnDebugUI phase (after ecs::OnUIFlush, where the 2D list is drawn)
//   - DebugUiFinish       (OnDebugUI) — ends the debug UI frame and hands its draw data to the RenderFrame
//   - EngineDebugPanel    (OnUpdate)  — built-in "Engine" panel: FPS, frame time, entity count
//   - SystemStatsPanel    (OnUpdate)  — built-in "System Stats" panel: world totals, per-system timing
//   - GpuTimingsPanel     (OnUpdate)  — built-in "GPU Timings" panel: GPU time per pass (debug UI builds only)
//
// Game panels are plain systems that call GetDebugUi(world)'s widgets, usually in OnUpdate.
class DebugUiModule {
public:
	explicit DebugUiModule(const flecs::world& world);
};

} // namespace engine::debug
