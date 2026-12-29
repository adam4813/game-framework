#pragma once

#include <flecs.h>

namespace engine::dev_panels {

// The engine's own debug panels, and the debug UI's way into the RenderFrame. They read what the render, profiling and
// window modules report, which is why they aren't part of the debug module itself:
//   - EngineDebugPanel    (OnUpdate)  — "Engine" panel: FPS, frame time, entity count
//   - SystemStatsPanel    (OnUpdate)  — "System Stats" panel: world totals, per-system timing
//   - GpuTimingsPanel     (OnUpdate)  — "GPU Timings" panel: GPU time per pass (debug UI builds only)
//   - DebugUiFinish       (OnDebugUI) — ends the debug UI frame and hands its draw data to the RenderFrame
class DevPanelsModule {
public:
	explicit DevPanelsModule(flecs::world& world);
};

} // namespace engine::dev_panels
