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
	// Outline what each shadow map holds: the cascades' boxes in the same colors, spot lights' cones in their own, and
	// a small cube around a point light whose sides are its six maps' views.
	bool draw_frustums{false};
	bool show_atlas{false}; // show the point and spot lights' shadow atlas in the System Stats panel
};

// The color cascade `layer` is shown in: red, green, blue, yellow, then again. The tint's own copy is in shadows.wgsl.
[[nodiscard]] core::Rgba CascadeColor(uint32_t layer);

// Adds the 12 edges of the volume `view` holds to `lines`.
void AppendFrustum(const ShadowView& view, core::Rgba color, std::vector<Line3D>& lines);

// Adds the outline of the cube whose faces are the six views of the point light `light`, with a line from the light to
// each corner. Its sides are kCubeOutline from the light, or its range if that's shorter: at its full range it would
// cross the whole scene.
inline constexpr float kCubeOutline = 0.5F;
void AppendCubeFaces(const RenderLight& light, std::vector<Line3D>& lines);

// Registers ShadowDebug and the system that adds the outlines to the Frame. Call after RegisterRenderExtraction: the
// system reads the Frame's draws, and adds to RenderFrame::lines since the LineQueue is already emptied.
void RegisterShadowDebug(const flecs::world& world);

} // namespace engine::render
