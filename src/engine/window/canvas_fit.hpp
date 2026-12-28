#pragma once

#include <algorithm>

#include "window_components.hpp"

namespace engine::window {

// Where the Canvas lands in a window: as large as fits at its own aspect ratio, centered, with bars on the two sides
// it doesn't fill. In the window's units, whichever the caller measures in (pixels, or SDL's window coordinates).
struct CanvasFit {
	float x{0.0F};     // left edge of the Canvas in the window
	float y{0.0F};     // top edge
	float scale{1.0F}; // window units per Canvas pixel

	// A window point in Canvas pixels. Points on a bar land outside 0..Canvas size.
	[[nodiscard]] float ToCanvasX(const float window_x) const { return (window_x - x) / scale; }
	[[nodiscard]] float ToCanvasY(const float window_y) const { return (window_y - y) / scale; }
};

// Fits `canvas` into a `window_width` by `window_height` window. A window with no size (minimized) gets a scale of 1 and
// no offset, so mapping through it never divides by zero.
[[nodiscard]] inline CanvasFit FitCanvas(const Canvas& canvas, const float window_width, const float window_height) {
	const auto canvas_width = static_cast<float>(canvas.width);
	const auto canvas_height = static_cast<float>(canvas.height);
	const float scale = std::min(window_width / canvas_width, window_height / canvas_height);
	if (!(scale > 0.0F)) {
		return {};
	}
	return {
		.x = (window_width - canvas_width * scale) / 2.0F,
		.y = (window_height - canvas_height * scale) / 2.0F,
		.scale = scale,
	};
}

} // namespace engine::window
