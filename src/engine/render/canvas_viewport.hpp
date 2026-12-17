#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <glm/vec2.hpp>

#include "engine/core/core.hpp"

// Where the Canvas lands in the window's real pixels (render phase 2, #149 section 8). Layout, the mouse and the 2D
// list stay in Canvas units (1280 x 720); the Renderer draws the 3D view and the 2D list at the window's pixels (the
// device pixel ratio on the web) in a letterboxed viewport, through the one scale and offset kept here.
namespace engine::render {

// The Canvas in a window: as large as fits at its own aspect ratio, centered, in whole window pixels, with bars on the
// two sides it doesn't fill. `scale` is window pixels per Canvas unit, taken from the rounded width.
struct CanvasViewport {
	int x{0};
	int y{0};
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
	// A window pixel in Canvas units. A point on a bar lands outside 0..Canvas size.
	[[nodiscard]] glm::vec2 ToCanvas(const glm::vec2 window) const {
		return {(window.x - static_cast<float>(x)) / scale, (window.y - static_cast<float>(y)) / scale};
	}
};

// Fits a Canvas of `canvas` units into a `window_width` by `window_height` pixel window. A window with no size
// (minimized) gets an empty viewport with a scale of 1, so mapping through it never divides by zero.
[[nodiscard]] inline CanvasViewport
FitCanvasViewport(const glm::ivec2 canvas, const uint32_t window_width, const uint32_t window_height) {
	if (canvas.x <= 0 || canvas.y <= 0) return {};
	const auto window_w = static_cast<int>(window_width);
	const auto window_h = static_cast<int>(window_height);
	const float fit = std::min(
		static_cast<float>(window_w) / static_cast<float>(canvas.x),
		static_cast<float>(window_h) / static_cast<float>(canvas.y)
	);
	const int width = std::min(static_cast<int>(std::lround(static_cast<float>(canvas.x) * fit)), window_w);
	const int height = std::min(static_cast<int>(std::lround(static_cast<float>(canvas.y) * fit)), window_h);
	if (width <= 0 || height <= 0) return {};
	return {
		.x = (window_w - width) / 2,
		.y = (window_h - height) / 2,
		.width = width,
		.height = height,
		.scale = static_cast<float>(width) / static_cast<float>(canvas.x),
	};
}

} // namespace engine::render
