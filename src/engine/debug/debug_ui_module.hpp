#pragma once

#include <flecs.h>

namespace engine::debug {

// Hosts the debug UI (platform::DebugUi) in the pipeline:
//   - registers the ecs::OnDebugUI phase (after ecs::OnUIFlush, where the 2D list is drawn)
//   - DebugUiFinish       (OnDebugUI) — ends the debug UI frame and hands its draw data to the RenderFrame
//   - EngineDebugPanel    (OnUpdate)  — built-in "Engine" panel: FPS, frame time, entity count
//   - SystemStatsPanel    (OnUpdate)  — built-in "System Stats" panel: world totals, per-system timing
//
// Game panels are plain systems that call Platform::GetDebugUi() widgets, usually in OnUpdate.
class DebugUiModule {
public:
	explicit DebugUiModule(const flecs::world& world);
};

} // namespace engine::debug
