#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <glm/vec4.hpp>

#include "engine/core/core.hpp"
#include "engine/ui/ui_draw_list.hpp"
#include "engine/window/canvas_fit.hpp"

// The 2D list as the WebGPU Renderer draws it (render phase 2, #149 section 8): one stream of quad instances for one
// instanced pipeline (canvas.wgsl), each a shape anti-aliased by its signed distance or a textured rect, in window
// pixels. The stream is cut into batches only where the texture or the clip changes. Worked out on the CPU, so the
// breaks are tested without a GPU. raylib's 2D rules are kept: its rounded corner radius, its outlines (inside a rect,
// outside a rounded one) and its thickness clamp, so a layout looks as it did.
namespace engine::render {

// What one instance draws: canvas.wgsl's shape kinds.
enum class CanvasShape : uint32_t {
	Box,        // a filled (rounded) box: a = center and half size, b.x = corner radius
	BoxOutline, // a (rounded) box's outline, inside its edge: as Box, plus b.y = the outline's width
	Line,       // a segment with flat ends, as raylib's: a = its ends, b.x = half its thickness
	Circle,     // a = center and radius (x, y, z)
	Triangle,   // a = two corners, b.xy = the third
	Textured,   // the quad sampled from texels a.xy (its top left) to a.zw (its bottom right), wrapped by its sampler
};

// One quad, laid out as canvas.wgsl's Instance (a vertex buffer stepped per instance). Window pixels throughout.
struct CanvasInstance {
	glm::vec4 quad{0.0F}; // x, y, width, height: the pixels the shape may touch
	glm::vec4 a{0.0F};    // by shape (CanvasShape)
	glm::vec4 b{0.0F};
	core::Rgba color{};
	CanvasShape shape{CanvasShape::Box};
};
static_assert(sizeof(CanvasInstance) == 56, "CanvasInstance follows canvas.wgsl's Instance");

// A scissor rect in window pixels.
struct ScissorRect {
	int x{0};
	int y{0};
	int width{0};
	int height{0};

	[[nodiscard]] bool operator==(const ScissorRect&) const = default;
};

// A run of instances drawn with one texture under one scissor rect. `texture` is the image Asset the run's textured
// rects sample (0 when it has none: shapes take any texture).
struct CanvasBatch {
	uint32_t first{0};
	uint32_t count{0};
	uint64_t texture{0};
	ScissorRect scissor{};
};

// A Frame's 2D list, ready to draw: its instances in paint order and the batches that cover them.
struct CanvasDraws {
	std::vector<CanvasInstance> instances;
	std::vector<CanvasBatch> batches;
	std::vector<core::Rect> clips; // scratch: the open clips, each cut to the ones around it, in Canvas units
};

// Turns `commands` (the RenderFrame's canvas, in paint order and Canvas units) into instances and batches in the
// window pixels of `viewport`, replacing what `out` held. With no clip open a batch's scissor is the viewport, so
// nothing 2D draws on the bars; a clip is cut to the clips around it, and a clip left open ends with the list. Text adds
// nothing yet (the SDF text atlas comes in a later change). Nothing draws into an empty viewport.
void BuildCanvasDraws(std::span<const ui::UIDrawCommand> commands, const window::CanvasFit& viewport, CanvasDraws& out);

} // namespace engine::render
