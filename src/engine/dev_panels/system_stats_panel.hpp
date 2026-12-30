#pragma once

#include <flecs.h>

namespace engine::dev_panels {

// Registers SystemStatsPanel (OnUpdate): the debug UI's "System Stats" panel, drawn from profiling::SystemStats.
// It shows the world's per-frame totals with a graph of each, the render stats, and a sortable table of systems
// grouped under collapsible module rollups, colored by severity, with a sparkline of each system's window. While the
// panel is open it marks SystemStats viewed, which keeps the sampler running. DevPanelsModule calls it.
void RegisterSystemStatsPanel(const flecs::world& world);

} // namespace engine::dev_panels
