#pragma once

#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>

#include "engine/render/render.hpp"

namespace engine::dev_panels {

// Singleton: the GPU timings panel's record of the Renderer's pass times (render::RenderStats::gpu_passes), one sample
// per Frame whose timestamps came back. Exists only while the debug UI is built in (ENGINE_DEBUG_UI).
struct GpuTimingsHistory {
	static constexpr size_t kSamples = 120;      // Frames the stacked graph shows
	static constexpr size_t kAverageWindow = 30; // Frames a pass's average covers

	struct Pass {
		std::string name;
		std::array<float, kSamples> ms{}; // a ring: the oldest sample is at GpuTimingsHistory::oldest
		float average_ms{0.0F};           // over the last kAverageWindow samples
	};

	std::vector<Pass> passes; // in the order each first ran
	size_t oldest{0};         // the ring index the next sample overwrites
	size_t recorded{0};       // samples recorded, up to kSamples

	// Adds one Frame's pass times. A pass not seen before gets a row (zero before this Frame); a known pass missing
	// from `frame` counts as 0 ms.
	void Record(std::span<const render::GpuPassTime> frame);
	// The sum of the passes' averages.
	[[nodiscard]] float TotalMs() const;
};

// Registers the GPU timings panel: GpuTimingsHistory, GpuTimingsRecord (PostFrame), which records each Frame's pass
// times the Renderer reported, and GpuTimingsPanel (OnUpdate), the debug UI's "GPU Timings" panel: a row per pass
// with its rolling average, the total, and a stacked graph of the history. Says "Not supported" without
// timestamp-query and marks a browser's numbers coarse. DevPanelsModule calls it only while the debug UI is built in, so
// a shipped build has no panel.
void RegisterGpuTimingsPanel(const flecs::world& world);

} // namespace engine::dev_panels
