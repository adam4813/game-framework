# Dev panels

The engine's own debug panels. They draw with the debug UI (`src/engine/debug/README.md`) from what the render, profiling
and window modules report, so they are a module of their own and the debug UI depends on none of those.

- **Engine**: FPS, frame time and the live entity count.
- **System Stats**: the world's per-frame totals (frame, system, merge, emit ms and observer runs) with a graph of
  each over the last samples; the render stats, led by the GPU line (the adapter, marked `software, slow` on WARP
  or lavapipe), with a **False color** exposure view (`render::ExposureDebug`), sliders for the level's
  `render::PostProcess`, **4x MSAA** and **Depth prepass** checkboxes and shadow sliders that edit `render::RenderSettings`, and checkboxes that color by cascade, outline the shadow maps' frustums and show the shadow atlas (`render::ShadowDebug`); and a
  sortable table of systems (ms, matched entities, a sparkline)
  under collapsible module rollups, colored by severity. The **Record telemetry** checkbox writes
  `stats-telemetry.jsonl` for `tools/stats-viewer.html`. It only draws: `profiling::SystemStats` holds the data,
  sampled by the profiling module while the panel is open or telemetry records (`src/engine/profiling/README.md`).
- **GPU Timings**: the Renderer's GPU time per pass (`RenderStats::gpu_passes`, up to 3 Frames late): a row per pass
  with its average over the last 30 samples, the total, and a stacked graph of the last 120. "Not supported" without
  `timestamp-query`; a browser's numbers are marked coarse (100 us). `GpuTimingsRecord` keeps the
  history in `GpuTimingsHistory` whether the panel is open or not. Registered only while the debug UI is built in, so a
  shipped build (`ENABLE_DEBUG_UI=OFF`) has no panel.

## Structure

| File | Purpose |
|---|---|
| `dev_panels_module.hpp/.cpp` | `EngineDebugPanel`, and `DebugUiFinish`, which hands the debug UI's draw data to the `RenderFrame`. |
| `system_stats_panel.hpp/.cpp` | `SystemStatsPanel`, drawn from `profiling::SystemStats`. |
| `gpu_timings_panel.hpp/.cpp` | `GpuTimingsPanel` and its `GpuTimingsHistory`, from `render::RenderStats`. |

`EngineContext` always imports it: without `DebugUiFinish` no panel, a game's included, reaches the screen.
