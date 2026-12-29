#pragma once

#include <cstdint>
#include <vector>

#include <flecs.h>

#include "line_queue.hpp"
#include "shadow_views.hpp"

namespace engine::render {

// Singleton, reflected: what the shadow debug views show, off by default. The System Stats panel switches them.
struct ShadowDebug {
	bool color_cascades{false}; // tint each lit surface by the cascade its shadow is read from
	bool draw_frustums{false};  // outline the box each cascade holds, in the same colors
};

// The color cascade `layer` is shown in: red, green, blue, yellow, then again. The tint's own copy is in shadows.wgsl.
[[nodiscard]] core::Rgba CascadeColor(uint32_t layer);

// Adds the 12 edges of the box `view` holds to `lines`.
void AppendFrustum(const ShadowView& view, core::Rgba color, std::vector<Line3D>& lines);

// Registers ShadowDebug and the system that adds the outlines to the Frame. Call after RegisterRenderExtraction: the
// system reads the Frame's draws, and adds to RenderFrame::lines since the LineQueue is already emptied.
void RegisterShadowDebug(const flecs::world& world);

} // namespace engine::render
