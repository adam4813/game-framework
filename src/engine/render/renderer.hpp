#pragma once

#include <cstdint>

#include "render_frame.hpp"
#include "render_stats.hpp"

namespace engine::render {

// What draws the Frame (ADR 0010). App calls Render once per Frame, after the world has run and before the window
// presents: the one call that crosses the seam. The Renderer pulls what it needs from the frame (it uploads new Assets
// and evicts gone ones itself) and keeps no pointer into it once Render returns. Implementation: WebGpuRenderer
// (render/webgpu/). A world with no Renderer (a server, the tests) still fills the RenderFrame.
class IRenderer {
public:
	virtual ~IRenderer() = default;

	// Draws `frame` onto the Canvas: the first view's 3D pass, its lines, the 2D list and the debug UI, in that order.
	virtual void Render(const RenderFrame& frame) = 0;

	// What the last Render did, for the stats overlays.
	[[nodiscard]] virtual const RenderStats& Stats() const = 0;

	// A debug hook (DeviceLossDrill): loses the GPU device as a driver reset would, so a later Render recovers from it.
	// False when there was no device to lose: a Renderer without one (a test's), one still recovering, or one whose
	// device was already made to go.
	virtual bool ForceDeviceLoss() { return false; }
};

// Singleton: the world's Renderer, owned by the EngineContext, or null in a world nothing draws (a server, the tests).
// For engine code that sets up drawing-only state; nothing draws through it.
struct RendererRef {
	IRenderer* ptr{nullptr};
};

// Singleton, a debug drill for device-loss recovery: while `losses` is above 0, the Renderer's GPU device is lost
// whenever it has one to lose (Renderer::ForceDeviceLoss), at most once a Frame, and `losses` counts down. Set it through the Remote API: 1 tries a recovery,
// 4 or more makes it give up (more than 3 losses in 60 s). Does nothing in a world with no Renderer.
struct DeviceLossDrill {
	int32_t losses{0};
};

} // namespace engine::render
