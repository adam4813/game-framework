#pragma once

#include <algorithm>
#include <cmath>

#include <glm/vec2.hpp>

#include "engine/core/core.hpp"
#include "window_components.hpp"

namespace engine::window {

// Where the Canvas lands in a window: as large as fits at its own aspect ratio, centered, in whole window pixels, with
// bars on the two sides it doesn't fill. Its one `scale` (window pixels per Canvas unit, from the rounded width) and
// offset are what both the Renderer draws through and the mouse is mapped back through, so a click lands on what was
// drawn under it. In whichever pixels the caller measures the window in: the surface's real pixels (the device pixel
// ratio on the web) for the WebGPU build, raylib's screen units for raylib.
struct CanvasFit {
	int x{0}; // left edge of the Canvas in the window
	int y{0}; // top edge
	int width{0};
	int height{0};
	float scale{1.0F};

	[[nodiscard]] glm::vec2 ToWindow(const glm::vec2 canvas) const {
		return {static_cast<float>(x) + canvas.x * scale, static_cast<float>(y) + canvas.y * scale};
	}
	[[nodiscard]] core::Rect RectToWindow(const core::Rect canvas) const {
		const glm::vec2 origin = ToWindow(glm::vec2{canvas.x, canvas.y});
		return {.x = origin.x, .y = origin.y, .w = canvas.w * scale, .h = canvas.h * scale};
	}
	// A window point in Canvas units. A point on a bar lands outside 0..Canvas size.
	[[nodiscard]] glm::vec2 ToCanvas(const glm::vec2 window) const {
		return {(window.x - static_cast<float>(x)) / scale, (window.y - static_cast<float>(y)) / scale};
	}
};

// Fits `canvas` into a `window_width` by `window_height` window. A window with no size (minimized) gets an empty fit
// with a scale of 1 and no offset, so mapping through it never divides by zero.
[[nodiscard]] inline CanvasFit FitCanvas(const Canvas& canvas, const int window_width, const int window_height) {
	if (canvas.width <= 0 || canvas.height <= 0) return {};
	const float fit = std::min(
		static_cast<float>(window_width) / static_cast<float>(canvas.width),
		static_cast<float>(window_height) / static_cast<float>(canvas.height)
	);
	const int width = std::min(static_cast<int>(std::lround(static_cast<float>(canvas.width) * fit)), window_width);
	const int height = std::min(static_cast<int>(std::lround(static_cast<float>(canvas.height) * fit)), window_height);
	if (width <= 0 || height <= 0) return {};
	return {
		.x = (window_width - width) / 2,
		.y = (window_height - height) / 2,
		.width = width,
		.height = height,
		.scale = static_cast<float>(width) / static_cast<float>(canvas.width),
	};
}

} // namespace engine::window
