#pragma once

#include "render_frame.hpp"
#include "render_stats.hpp"

namespace engine::render {

// What draws the Frame (ADR 0010). App calls Render once per Frame, after the world has run and before the window
// presents: the one call that crosses the seam. The Renderer pulls what it needs from the frame (it uploads new Assets
// and evicts gone ones itself) and keeps no pointer into it once Render returns. Implementations: RaylibRenderer
// (render/raylib/). A world with no Renderer (a server, the tests) still fills the RenderFrame.
class Renderer {
public:
	virtual ~Renderer() = default;

	// Draws `frame` onto the Canvas: the first view's 3D pass, its lines, the 2D list and the debug UI, in that order.
	virtual void Render(const RenderFrame& frame) = 0;

	// What the last Render did, for the stats overlays.
	[[nodiscard]] virtual const RenderStats& Stats() const = 0;
};

// Singleton: the world's Renderer, owned by the EngineContext, or null in a world nothing draws (a server, the tests).
// For engine code that sets up drawing-only state; nothing draws through it.
struct RendererRef {
	Renderer* ptr{nullptr};
};

} // namespace engine::render
