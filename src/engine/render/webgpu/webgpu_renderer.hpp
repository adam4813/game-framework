#pragma once

#include "engine/gfx/gfx.hpp"
#include "engine/render/renderer.hpp"
#include "webgpu_imgui.hpp"

namespace engine::render {

// The Renderer on WebGPU (render phase 2, #149), built with ENGINE_RENDERER=webgpu. So far it clears the window's
// surface to the Frame's clear color and draws the debug UI on top; the 3D pass, lines and the 2D list come in later
// changes. It draws straight onto the window at its own size: there is no Canvas texture yet. Construct it after the
// window's surface exists (window::SdlWindow::AttachGpu); the window outlives it.
class WebGpuRenderer final : public Renderer {
public:
	WebGpuRenderer(gfx::Gpu gpu, gfx::Surface& surface);

	void Render(const RenderFrame& frame) override;
	[[nodiscard]] const RenderStats& Stats() const override { return stats_; }

private:
	gfx::Gpu gpu_;
	gfx::Surface& surface_;
#ifdef ENGINE_DEBUG_UI
	WebGpuImGui debug_ui_;
#endif
	gfx::GpuTimer timer_; // GPU time per pass, into stats_.gpu_passes
	RenderStats stats_;   // the batch counts stay zero: nothing is batched yet
};

} // namespace engine::render
