#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"
#include "ui_components.hpp"

namespace engine::ui {

// The texel region and screen rectangle a textured draw resolves to: `src` in texels, `dest` in pixels.
struct ImageRects {
	core::Rect src{};
	core::Rect dest{};
};

// Resolves how `fit` maps `source` (a texel sub-rect; a zero width or height means the whole texture) into
// `dest`, given the texture's size in texels. Pure, so the fit math is tested without a window. When the
// texture's size is unknown (zero) and no source rect is given, the result is a Tile, as nothing better
// can be computed.
[[nodiscard]] inline ImageRects
ResolveImageRects(const FitMode fit, const core::Rect dest, const core::Rect source, const glm::vec2 texture_size) {
	const bool has_source = source.w > 0.0F && source.h > 0.0F;
	if (!has_source && (texture_size.x <= 0.0F || texture_size.y <= 0.0F)) {
		return {.src = {.x = 0.0F, .y = 0.0F, .w = dest.w, .h = dest.h}, .dest = dest};
	}
	const core::Rect src =
		has_source ? source : core::Rect{.x = 0.0F, .y = 0.0F, .w = texture_size.x, .h = texture_size.y};

	switch (fit) {
	case FitMode::Stretch: return {.src = src, .dest = dest};
	case FitMode::Tile: return {.src = {.x = src.x, .y = src.y, .w = dest.w, .h = dest.h}, .dest = dest};
	case FitMode::Fit:
	{
		const float scale = std::min(dest.w / src.w, dest.h / src.h);
		const float w = src.w * scale;
		const float h = src.h * scale;
		return {
			.src = src,
			.dest = {.x = dest.x + (dest.w - w) / 2.0F, .y = dest.y + (dest.h - h) / 2.0F, .w = w, .h = h}
		};
	}
	case FitMode::Fill:
	{
		const float scale = std::max(dest.w / src.w, dest.h / src.h);
		const float w = dest.w / scale;
		const float h = dest.h / scale;
		return {
			.src = {.x = src.x + (src.w - w) / 2.0F, .y = src.y + (src.h - h) / 2.0F, .w = w, .h = h},
			.dest = dest
		};
	}
	}
	return {.src = src, .dest = dest};
}

// The part of `dest` an Image's fill overlay covers: the unfilled portion. `fill` is clamped to 0..1 (NaN counts
// as 0). Vertical fills from the bottom up, so the overlay covers the top (1 - fill) of the height; Horizontal
// fills from the left, so the overlay covers the right (1 - fill) of the width. Returns an empty rect (zero width
// or height) when fully filled.
[[nodiscard]] inline core::Rect FillOverlayRect(const FillMode mode, const core::Rect dest, const float fill) {
	const float f = fill > 0.0F ? std::min(fill, 1.0F) : 0.0F;
	const float unfilled = 1.0F - f;
	if (mode == FillMode::Horizontal) {
		const float w = dest.w * unfilled;
		return {.x = dest.x + dest.w - w, .y = dest.y, .w = w, .h = dest.h};
	}
	return {.x = dest.x, .y = dest.y, .w = dest.w, .h = dest.h * unfilled};
}

// The triangles of a Radial fill overlay: the unfilled sector of `dest`, from the fill's sweep edge clockwise to
// straight up. The fill starts at the top and sweeps clockwise, so `fill` 0 covers the whole rect (five triangles
// around the center) and `fill` 1 covers nothing. `fill` is clamped to 0..1 (NaN counts as 0). Every triangle has the
// rect's center as its first vertex.
struct OverlayTriangle {
	std::array<glm::vec2, 3> v{};
};
[[nodiscard]] inline std::vector<OverlayTriangle> RadialOverlayTriangles(const core::Rect dest, const float fill) {
	constexpr float kTwoPi = 6.28318530718F;
	constexpr float kEpsilon = 1e-4F;
	const float f = fill > 0.0F ? std::min(fill, 1.0F) : 0.0F;
	if (f >= 1.0F || dest.w <= 0.0F || dest.h <= 0.0F) return {};

	const glm::vec2 center{dest.x + dest.w / 2.0F, dest.y + dest.h / 2.0F};
	const float hx = dest.w / 2.0F;
	const float hy = dest.h / 2.0F;
	const float start = f * kTwoPi;
	// Where the ray from the center at `angle` (0 = up, increasing clockwise) leaves the rect.
	const auto edge_point = [&](const float angle) {
		const float dx = std::sin(angle);
		const float dy = -std::cos(angle);
		const float tx = std::abs(dx) > 1e-6F ? hx / std::abs(dx) : std::numeric_limits<float>::infinity();
		const float ty = std::abs(dy) > 1e-6F ? hy / std::abs(dy) : std::numeric_limits<float>::infinity();
		const float t = std::min(tx, ty);
		return glm::vec2{center.x + dx * t, center.y + dy * t};
	};

	// The sector's outline, clockwise: the sweep edge, every corner past it, then the top-center.
	const float corner = std::atan2(hx, hy); // the top-right corner's angle from straight up
	const std::array<std::pair<float, glm::vec2>, 4> corners{{
		{corner, {dest.x + dest.w, dest.y}},
		{kTwoPi / 2.0F - corner, {dest.x + dest.w, dest.y + dest.h}},
		{kTwoPi / 2.0F + corner, {dest.x, dest.y + dest.h}},
		{kTwoPi - corner, {dest.x, dest.y}},
	}};
	std::vector<glm::vec2> outline{edge_point(start)};
	for (const auto& [angle, point] : corners) {
		if (angle > start + kEpsilon) outline.push_back(point);
	}
	outline.emplace_back(center.x, dest.y);

	std::vector<OverlayTriangle> triangles;
	for (std::size_t i = 0; i + 1 < outline.size(); ++i) {
		const glm::vec2 a = outline[i] - center;
		const glm::vec2 b = outline[i + 1] - center;
		if (std::abs(a.x * b.y - a.y * b.x) <= kEpsilon) continue; // collinear with the center: no area
		triangles.push_back({{center, outline[i], outline[i + 1]}});
	}
	return triangles;
}

// Splits a nine-slice into draw rects. `texture_size` is the whole texture in texels, `dest` the element's rect in
// pixels. Calls `emit(ImageRects)` for each piece (up to nine when stretching; edges and center repeat into several
// when `nine.tile` is set, the last repeat cropped). Corners keep their native size; insets larger than the texture
// or the target shrink proportionally, so no piece has a negative size and nothing overdraws. Does nothing for an
// empty target or an unknown texture size. Pure and allocation-free, so it is tested without a window.
template<typename Emit>
void ForEachNineSliceRect(const NineSlice& nine, const core::Rect dest, const glm::vec2 texture_size, Emit&& emit) {
	if (dest.w <= 0.0F || dest.h <= 0.0F || texture_size.x <= 0.0F || texture_size.y <= 0.0F) {
		return;
	}
	// Source insets, shrunk when a pair exceeds the texture.
	const auto clamp_pair = [](float a, float b, const float total) {
		a = std::max(a, 0.0F);
		b = std::max(b, 0.0F);
		if (a + b > total && a + b > 0.0F) {
			const float f = total / (a + b);
			a *= f;
			b *= f;
		}
		return std::pair{a, b};
	};
	const auto [sl, sr] = clamp_pair(nine.left, nine.right, texture_size.x);
	const auto [st, sb] = clamp_pair(nine.top, nine.bottom, texture_size.y);
	// Destination insets, shrunk when a pair exceeds the target.
	const auto [dl, dr] = clamp_pair(sl, sr, dest.w);
	const auto [dt, db] = clamp_pair(st, sb, dest.h);

	// One axis: three bands of {src offset, src size, dest offset, dest size, repeatable}.
	struct Band {
		float s0, sn, d0, dn;
		bool repeat;
	};
	const auto bands = [](const float sa,
						  const float sb2,
						  const float da,
						  const float db2,
						  const float tex,
						  const float size,
						  const bool tile) {
		return std::array<Band, 3>{{
			{0.0F, sa, 0.0F, da, false},
			{sa, tex - sa - sb2, da, size - da - db2, tile},
			{tex - sb2, sb2, size - db2, db2, false},
		}};
	};
	const auto xs = bands(sl, sr, dl, dr, texture_size.x, dest.w, nine.tile);
	const auto ys = bands(st, sb, dt, db, texture_size.y, dest.h, nine.tile);

	for (const Band& y : ys) {
		for (const Band& x : xs) {
			if (x.sn <= 0.0F || y.sn <= 0.0F || x.dn <= 0.0F || y.dn <= 0.0F) {
				continue;
			}
			const float step_x = x.repeat ? x.sn : x.dn;
			const float step_y = y.repeat ? y.sn : y.dn;
			for (float oy = 0.0F; oy < y.dn; oy += step_y) {
				const float h = std::min(step_y, y.dn - oy);
				for (float ox = 0.0F; ox < x.dn; ox += step_x) {
					const float w = std::min(step_x, x.dn - ox);
					// A repeated piece is cropped 1:1; a stretched one maps its whole band.
					const float sw = x.repeat ? w : x.sn;
					const float sh = y.repeat ? h : y.sn;
					emit(
						ImageRects{
							.src = {.x = x.s0, .y = y.s0, .w = sw, .h = sh},
							.dest = {.x = dest.x + x.d0 + ox, .y = dest.y + y.d0 + oy, .w = w, .h = h}
						}
					);
				}
			}
		}
	}
}

} // namespace engine::ui
