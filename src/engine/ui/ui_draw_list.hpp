#pragma once

#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"

// Presentation layer for the data-driven 2D UI — the "view/presentation split". The build systems
// draw nothing themselves: they translate the resolved UI tree (the "view", computed from
// parent/child relationships + UIRect) into a flat list of primitive draw commands (this
// UIDrawList singleton) during the build phase, and a single flush system moves them into the
// RenderFrame during a later phase.
//
// Draw order is fully determined by the build walk, NOT by ECS archetype/registration/iteration
// order. Every command carries:
//   - `layer`: the z-index (from UIElement.z_index, inherited by descendants). Higher layers always
//      composite on top, so e.g. a Modal (high z) paints above all base UI.
//   - `seq`:   a monotonically increasing sequence number stamped on each push, i.e. the tree
//      pre-order position. Within a layer this preserves "parent before child, earlier sibling
//      before later sibling", so a later-authored element reliably paints on top of an earlier one.
//      "Sibling" order is the order they were added: UIRect brings flecs::OrderedChildren, so children() is not
//      grouped by archetype. A parent that had mixed-archetype children before it got UIRect keeps those in
//      archetype order; later ones follow in order.
//
// The renderer sorts by (layer, seq), which is a total order independent of how the underlying
// entities happen to be stored or iterated — fixing the class of bug where an element rendered on
// top of another purely because of creation/archetype order.
namespace engine::ui {

// The layers of 2D draws pushed from outside the UI tree, at the two ends of the order so no z_index passes them. A
// scene's DrawUI overlay paints under every UI element; a debug overlay (the path debug draw) paints over all of it.
inline constexpr int kSceneOverlayLayer = std::numeric_limits<int>::min();
inline constexpr int kDebugOverlayLayer = std::numeric_limits<int>::max();

// Kind of 2D primitive a queued UIDrawCommand represents.
enum class UIDrawKind : std::uint8_t {
	Rect,
	RoundedRect,
	RectLines,
	RoundedRectLines,
	Text,
	Line,
	Circle,
	Triangle,     // the filled triangle p0, p1, p2 (either winding)
	TexturedRect, // `src` texels of image Asset `texture` drawn into `rect`, modulated by `color` (tint)
	BeginClip,    // push a scissor rectangle (intersected with any active clip)
	EndClip,      // pop the last scissor rectangle
};

// One queued 2D draw call. Only the fields relevant to `kind` are meaningful. Commands are sorted
// by (layer, seq); see the file header for the ordering model.
struct UIDrawCommand {
	UIDrawKind kind{UIDrawKind::Rect};
	core::Rect rect{};      // rect-based kinds
	core::Rgba color{};     // all kinds
	float roundness{0.0F};  // (Rounded)Rect(Lines)
	float thickness{1.0F};  // *Lines, Line
	glm::vec2 p0{0.0F};     // Text position / Line start / Circle centre
	glm::vec2 p1{0.0F};     // Line end / Triangle vertex
	glm::vec2 p2{0.0F};     // Triangle vertex
	float radius{0.0F};     // Circle
	uint64_t texture{0};    // TexturedRect: the image Asset entity
	core::Rect src{};       // TexturedRect: texel region drawn into `rect`; larger than the texture = repeats
	std::string text;       // Text
	float font_size{20.0F}; // Text
	uint64_t font{0};       // Text: the font Asset entity (font::UseFont); 0 for the world's default font
	int layer{0};           // primary sort key (z_index)
	int seq{0};             // secondary sort key (tree pre-order paint sequence, stamped on push)
};

// Singleton: the Frame's one 2D list. Every 2D draw is a command pushed here; nothing else draws in 2D. The build
// system clears and refills it in PreStore, scene overlays and debug overlays push in OnUI (SceneBase::DrawUI is
// handed it at kSceneOverlayLayer), and the flush system draws and clears it in OnUIFlush. Push* stamps each command
// with the current `layer` and the next `seq`, so game/scripting code may also enqueue custom overlay draws
// through the same list (call SetLayer first to choose the compositing layer); anything pushed
// after the build runs paints above it within the same layer.
struct UIDrawList {
	std::vector<UIDrawCommand> commands;

	// Draw state applied to subsequent pushes. `layer` is set by the build walk per element (and may
	// be set by custom overlay code); `seq` auto-increments on every push so paint order follows
	// push (== tree pre-order) order.
	int layer{0};
	int seq{0};

	void Clear() {
		commands.clear();
		layer = 0;
		seq = 0;
	}

	// Set the active z-layer stamped onto subsequent pushes (e.g. a Modal subtree raises its layer). The build leaves it
	// at 0 for the OnUI overlays; one that wants another layer sets it before pushing.
	void SetLayer(const int value) { layer = value; }

	void PushRect(const core::Rect r, const core::Rgba color) {
		commands.push_back({.kind = UIDrawKind::Rect, .rect = r, .color = color, .layer = layer, .seq = seq++});
	}

	void PushRoundedRect(const core::Rect r, const float roundness, const core::Rgba color) {
		commands.push_back(
			{.kind = UIDrawKind::RoundedRect,
			 .rect = r,
			 .color = color,
			 .roundness = roundness,
			 .layer = layer,
			 .seq = seq++}
		);
	}

	void PushRectLines(const core::Rect r, const float thickness, const core::Rgba color) {
		commands.push_back(
			{.kind = UIDrawKind::RectLines,
			 .rect = r,
			 .color = color,
			 .thickness = thickness,
			 .layer = layer,
			 .seq = seq++}
		);
	}

	void
	PushRoundedRectLines(const core::Rect r, const float roundness, const float thickness, const core::Rgba color) {
		commands.push_back(
			{.kind = UIDrawKind::RoundedRectLines,
			 .rect = r,
			 .color = color,
			 .roundness = roundness,
			 .thickness = thickness,
			 .layer = layer,
			 .seq = seq++}
		);
	}

	// Queue `text` (UTF-8) at (x, y) in font Asset `font` (its entity id), or the world's default font when 0. Measure
	// it with font::MeasureText in the same font.
	void PushText(
		std::string text,
		const float x,
		const float y,
		const float font_size,
		const core::Rgba color,
		const uint64_t font = 0
	) {
		commands.push_back(
			{.kind = UIDrawKind::Text,
			 .color = color,
			 .p0 = {x, y},
			 .text = std::move(text),
			 .font_size = font_size,
			 .font = font,
			 .layer = layer,
			 .seq = seq++}
		);
	}

	void PushLine(const glm::vec2 a, const glm::vec2 b, const float thickness, const core::Rgba color) {
		commands.push_back(
			{.kind = UIDrawKind::Line,
			 .color = color,
			 .thickness = thickness,
			 .p0 = a,
			 .p1 = b,
			 .layer = layer,
			 .seq = seq++}
		);
	}

	void PushCircle(const glm::vec2 center, const float radius, const core::Rgba color) {
		commands.push_back(
			{.kind = UIDrawKind::Circle, .color = color, .p0 = center, .radius = radius, .layer = layer, .seq = seq++}
		);
	}

	void PushTriangle(const glm::vec2 a, const glm::vec2 b, const glm::vec2 c, const core::Rgba color) {
		commands.push_back(
			{.kind = UIDrawKind::Triangle, .color = color, .p0 = a, .p1 = b, .p2 = c, .layer = layer, .seq = seq++}
		);
	}

	// Queue a textured rect: image Asset `texture` (its entity id) tiled into `r` at 1:1 texel-to-pixel, modulated by
	// `tint`.
	void PushTexturedRect(const uint64_t texture, const core::Rect r, const core::Rgba tint) {
		PushTexturedRect(texture, r, {.x = 0.0F, .y = 0.0F, .w = r.w, .h = r.h}, tint);
	}

	// Queue a textured rect with an explicit texel region: `src` of image Asset `texture` is drawn into `r`, modulated
	// by `tint`. Resolve a fit mode into `src` and `r` first with ResolveImageRects (ui_image.hpp), with the texture's
	// size from its assets::ImageData.
	void PushTexturedRect(const uint64_t texture, const core::Rect r, const core::Rect src, const core::Rgba tint) {
		commands.push_back(
			{.kind = UIDrawKind::TexturedRect,
			 .rect = r,
			 .color = tint,
			 .texture = texture,
			 .src = src,
			 .layer = layer,
			 .seq = seq++}
		);
	}

	void PushBeginClip(const core::Rect r) {
		commands.push_back({.kind = UIDrawKind::BeginClip, .rect = r, .layer = layer, .seq = seq++});
	}

	void PushEndClip() { commands.push_back({.kind = UIDrawKind::EndClip, .layer = layer, .seq = seq++}); }
};

} // namespace engine::ui
