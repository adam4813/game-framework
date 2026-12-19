#include "canvas_batch.hpp"

#include <algorithm>
#include <cmath>

namespace engine::render {

namespace {

using core::Rect;
using ui::UIDrawCommand;
using ui::UIDrawKind;

// How far a shape's quad reaches past it, in window pixels: room for its anti-aliased edge.
constexpr float kEdge = 1.0F;

Rect Intersect(const Rect a, const Rect b) {
	const float x0 = std::max(a.x, b.x);
	const float y0 = std::max(a.y, b.y);
	const float x1 = std::min(a.x + a.w, b.x + b.w);
	const float y1 = std::min(a.y + a.h, b.y + b.h);
	return {.x = x0, .y = y0, .w = std::max(0.0F, x1 - x0), .h = std::max(0.0F, y1 - y0)};
}

// `pixel` rounded to a whole pixel and kept within [low, high].
int PixelWithin(const float pixel, const int low, const int high) {
	return std::clamp(static_cast<int>(std::lround(pixel)), low, high);
}

// The window pixels a Canvas clip covers, cut to the viewport.
ScissorRect ScissorOf(const Rect clip, const window::CanvasFit& viewport) {
	const Rect window = viewport.RectToWindow(clip);
	const int x0 = PixelWithin(window.x, viewport.x, viewport.x + viewport.width);
	const int y0 = PixelWithin(window.y, viewport.y, viewport.y + viewport.height);
	const int x1 = PixelWithin(window.x + window.w, viewport.x, viewport.x + viewport.width);
	const int y1 = PixelWithin(window.y + window.h, viewport.y, viewport.y + viewport.height);
	return {.x = x0, .y = y0, .width = std::max(0, x1 - x0), .height = std::max(0, y1 - y0)};
}

// A box shape over the Canvas rect `rect` with a corner radius and an outline width in Canvas units (0 width: filled).
CanvasInstance
Box(const window::CanvasFit& viewport, const Rect rect, const float radius, const float width, const core::Rgba color) {
	const Rect window = viewport.RectToWindow(rect);
	const glm::vec2 half{window.w * 0.5F, window.h * 0.5F};
	const glm::vec2 center{window.x + half.x, window.y + half.y};
	return {
		.quad = {center.x - half.x - kEdge, center.y - half.y - kEdge, window.w + 2 * kEdge, window.h + 2 * kEdge},
		.a = {center, half},
		.b = {radius * viewport.scale, width * viewport.scale, 0.0F, 0.0F},
		.color = color,
		.shape = width > 0.0F ? CanvasShape::BoxOutline : CanvasShape::Box,
	};
}

// raylib's corner radius: roundness (at most 1) times half the shorter side.
float CornerRadius(const Rect rect, const float roundness) {
	return std::min(roundness, 1.0F) * std::min(rect.w, rect.h) * 0.5F;
}

// raylib's outline inside a rect: a width over the rect's width or height is cut to half its shorter side.
float OutlineWidth(const Rect rect, const float thickness) {
	if (thickness > rect.w || thickness > rect.h) return std::min(rect.w, rect.h) * 0.5F;
	return thickness;
}

// The quad around window points `points`, a pixel past them and `pad` more.
glm::vec4 QuadAround(const std::span<const glm::vec2> points, const float pad) {
	glm::vec2 low = points.front();
	glm::vec2 high = points.front();
	for (const glm::vec2 p : points) {
		low = glm::min(low, p);
		high = glm::max(high, p);
	}
	const float reach = pad + kEdge;
	return {low.x - reach, low.y - reach, high.x - low.x + 2 * reach, high.y - low.y + 2 * reach};
}

// The instance `cmd` draws into `out`, or false for a command that draws nothing.
bool InstanceOf(const UIDrawCommand& cmd, const window::CanvasFit& viewport, CanvasInstance& out) {
	switch (cmd.kind) {
	case UIDrawKind::Rect: out = Box(viewport, cmd.rect, 0.0F, 0.0F, cmd.color); return true;
	case UIDrawKind::RoundedRect:
	{
		// raylib draws a plain rect for no roundness or a rect under a unit wide.
		const bool rounded = cmd.roundness > 0.0F && cmd.rect.w >= 1.0F && cmd.rect.h >= 1.0F;
		const float radius = rounded ? CornerRadius(cmd.rect, cmd.roundness) : 0.0F;
		out = Box(viewport, cmd.rect, radius, 0.0F, cmd.color);
		return true;
	}
	case UIDrawKind::RectLines:
	{
		const float width = OutlineWidth(cmd.rect, cmd.thickness);
		if (!(width > 0.0F)) return false;
		out = Box(viewport, cmd.rect, 0.0F, width, cmd.color);
		return true;
	}
	case UIDrawKind::RoundedRectLines:
	{
		// raylib draws it outside the rect: the outline's outer corners are rounder by its width. With no roundness,
		// it is a plain outline inside the rect grown by the width.
		const float thickness = std::max(cmd.thickness, 0.0F);
		const Rect outer{
			.x = cmd.rect.x - thickness,
			.y = cmd.rect.y - thickness,
			.w = cmd.rect.w + 2 * thickness,
			.h = cmd.rect.h + 2 * thickness
		};
		if (cmd.roundness <= 0.0F) {
			const float width = OutlineWidth(outer, thickness);
			if (!(width > 0.0F)) return false;
			out = Box(viewport, outer, 0.0F, width, cmd.color);
			return true;
		}
		const float radius = CornerRadius(cmd.rect, cmd.roundness);
		if (!(radius > 0.0F) || !(thickness > 0.0F)) return false;
		out = Box(viewport, outer, radius + thickness, thickness, cmd.color);
		return true;
	}
	case UIDrawKind::Line:
	{
		const glm::vec2 ends[2] = {viewport.ToWindow(cmd.p0), viewport.ToWindow(cmd.p1)};
		const float half = cmd.thickness * viewport.scale * 0.5F;
		if (!(half > 0.0F) || ends[0] == ends[1]) return false; // raylib draws nothing
		out = {
			.quad = QuadAround(ends, half),
			.a = {ends[0], ends[1]},
			.b = {half, 0.0F, 0.0F, 0.0F},
			.color = cmd.color,
			.shape = CanvasShape::Line,
		};
		return true;
	}
	case UIDrawKind::Circle:
	{
		const glm::vec2 center = viewport.ToWindow(cmd.p0);
		const float radius = cmd.radius * viewport.scale;
		const glm::vec2 points[1] = {center};
		out = {
			.quad = QuadAround(points, radius),
			.a = {center, radius, 0.0F},
			.color = cmd.color,
			.shape = CanvasShape::Circle,
		};
		return true;
	}
	case UIDrawKind::Triangle:
	{
		const glm::vec2 corners[3] = {viewport.ToWindow(cmd.p0), viewport.ToWindow(cmd.p1), viewport.ToWindow(cmd.p2)};
		out = {
			.quad = QuadAround(corners, 0.0F),
			.a = {corners[0], corners[1]},
			.b = {corners[2], 0.0F, 0.0F},
			.color = cmd.color,
			.shape = CanvasShape::Triangle,
		};
		return true;
	}
	case UIDrawKind::TexturedRect:
	{
		const Rect window = viewport.RectToWindow(cmd.rect);
		out = {
			.quad = {window.x, window.y, window.w, window.h},
			.a = {cmd.src.x, cmd.src.y, cmd.src.x + cmd.src.w, cmd.src.y + cmd.src.h},
			.color = cmd.color,
			.shape = CanvasShape::Textured,
		};
		return true;
	}
	case UIDrawKind::Text:
	case UIDrawKind::BeginClip:
	case UIDrawKind::EndClip: return false;
	}
	return false;
}

// Adds `instance`, which samples Asset `texture`'s texture (0: none), to the open batch when it can join it, or to a
// new batch under `scissor`.
void Append(CanvasDraws& out, const CanvasInstance& instance, const uint64_t texture, const ScissorRect& scissor) {
	// A shape samples nothing, so it joins any open batch with its scissor; a textured rect or glyph needs its texture.
	const bool joins = !out.batches.empty()
					   && out.batches.back().scissor == scissor
					   && (texture == 0 || out.batches.back().texture == 0 || out.batches.back().texture == texture);
	if (!joins) {
		out.batches.push_back({.first = static_cast<uint32_t>(out.instances.size()), .scissor = scissor});
	}
	CanvasBatch& batch = out.batches.back();
	if (texture != 0) batch.texture = texture;
	++batch.count;
	out.instances.push_back(instance);
}

// Adds a glyph instance for each inked glyph of text command `cmd` in `font`, where LayoutText puts it.
void AppendText(
	const UIDrawCommand& cmd,
	const CanvasFont& font,
	const window::CanvasFit& viewport,
	const ScissorRect& scissor,
	CanvasDraws& out
) {
	font::LayoutText(font.metrics, cmd.text, cmd.font_size, out.glyphs);
	const float texel = cmd.font_size / static_cast<float>(font::kSdfSize); // Canvas units a texel covers
	// The field's value runs over `spread` texels per unit, so per unit it covers this many window pixels.
	const float pixels_per_value = font.atlas.spread * texel * viewport.scale;
	for (const font::PlacedGlyph& placed : out.glyphs) {
		if (placed.codepoint >= font.atlas.glyphs.size()) continue;
		const font::SdfGlyph& glyph = font.atlas.glyphs[placed.codepoint];
		if (glyph.width == 0 || glyph.height == 0) continue; // no ink
		const Rect rect{
			.x = cmd.p0.x + placed.x + glyph.left * cmd.font_size,
			.y = cmd.p0.y + placed.y + glyph.top * cmd.font_size,
			.w = static_cast<float>(glyph.width) * texel,
			.h = static_cast<float>(glyph.height) * texel,
		};
		const Rect window = viewport.RectToWindow(rect);
		const CanvasInstance instance{
			.quad = {window.x, window.y, window.w, window.h},
			.a = glm::vec4{glyph.x, glyph.y, glyph.x + glyph.width, glyph.y + glyph.height},
			.b = {pixels_per_value, font.atlas.edge, 0.0F, 0.0F},
			.color = cmd.color,
			.shape = CanvasShape::Glyph,
		};
		Append(out, instance, cmd.font, scissor);
	}
}

} // namespace

void BuildCanvasDraws(
	const std::span<const UIDrawCommand> commands,
	const window::CanvasFit& viewport,
	CanvasDraws& out,
	const CanvasFonts& fonts
) {
	out.instances.clear();
	out.batches.clear();
	out.clips.clear();
	if (viewport.width <= 0 || viewport.height <= 0) return;
	const ScissorRect whole{.x = viewport.x, .y = viewport.y, .width = viewport.width, .height = viewport.height};
	ScissorRect scissor = whole;

	for (const UIDrawCommand& cmd : commands) {
		if (cmd.kind == UIDrawKind::BeginClip) {
			out.clips.push_back(out.clips.empty() ? cmd.rect : Intersect(out.clips.back(), cmd.rect));
			scissor = ScissorOf(out.clips.back(), viewport);
			continue;
		}
		if (cmd.kind == UIDrawKind::EndClip) {
			if (!out.clips.empty()) out.clips.pop_back();
			scissor = out.clips.empty() ? whole : ScissorOf(out.clips.back(), viewport);
			continue;
		}
		if (cmd.kind == UIDrawKind::Text) {
			const CanvasFont* font = fonts ? fonts(cmd.font) : nullptr;
			if (font != nullptr) {
				AppendText(cmd, *font, viewport, scissor, out);
			}
			continue;
		}
		CanvasInstance instance;
		if (!InstanceOf(cmd, viewport, instance)) continue;
		Append(out, instance, cmd.kind == UIDrawKind::TexturedRect ? cmd.texture : 0, scissor);
	}
}

} // namespace engine::render
