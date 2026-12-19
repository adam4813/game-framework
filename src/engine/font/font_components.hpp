#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <flecs.h>

// Font Assets (ADR 0012) and their metrics, read on the CPU with stb_truetype, so a headless world measures text.
namespace engine::font {

// Extra space between two glyphs, as a fraction of the font size: what MeasureText adds and the drawing side draws.
inline constexpr float kGlyphSpacing = 0.02F;

// The pixel size the drawing side rasterizes a font file at; text at other sizes is scaled from it. A glyph's advance
// is a whole number of pixels at this size, so MeasureText rounds the same way and agrees with what is drawn.
inline constexpr int kRasterSize = 96;

// The codepoints a font Asset measures and the drawing side loads: printable ASCII and Latin-1 (accented letters,
// « », ×, ·). Any other codepoint measures as '?'.
inline constexpr char32_t kFirstCodepoint = 32;
inline constexpr char32_t kLastCodepoint = 255;
[[nodiscard]] constexpr bool IsMeasured(const char32_t c) {
	return c >= kFirstCodepoint && c <= kLastCodepoint && (c < 127 || c >= 160);
}
// Every IsMeasured codepoint, in order: what a font Asset measures and the drawing side rasterizes.
inline constexpr auto kMeasuredCodepoints = [] {
	std::array<char32_t, (127 - kFirstCodepoint) + (kLastCodepoint + 1 - 160)> codepoints{};
	size_t n = 0;
	for (char32_t c = kFirstCodepoint; c <= kLastCodepoint; ++c) {
		if (IsMeasured(c)) {
			codepoints[n++] = c;
		}
	}
	return codepoints;
}();

// The font Asset for a path (documented in font_module.hpp), declared here for UseFont to name as its loader.
[[nodiscard]] flecs::entity LoadFont(const flecs::world& world, std::string_view path);

// Asset Role: the font an entity's text uses. `label.add<font::UseFont>(font::LoadFont(world, path))`. An entity with
// none uses the world's default font (DefaultFont). Level JSON: "font": {"path": "fonts/x.ttf"}.
struct UseFont {
	static constexpr auto kLoad = &LoadFont;
};

// The pixels between one line of text and the next beyond the font size, as raylib draws a '\n'.
inline constexpr float kLineSpacing = 2.0F;

// The key of the kerning between codepoint `left` and the `right` one after it (FontMetrics::kerning).
[[nodiscard]] constexpr uint64_t KerningPair(const char32_t left, const char32_t right) {
	return (static_cast<uint64_t>(left) << 32U) | right;
}

// A font Asset's metrics on the CPU. `advances[c]` is codepoint c's advance as a fraction of the font size (the
// pixel height from the top of the tallest glyph to the bottom of the lowest), for every IsMeasured codepoint; 0 for
// the rest. `kerning` holds the font's non-zero pair adjustments (added to the left glyph's advance), by KerningPair,
// in the same unit. Empty when the font file failed to load: every text then measures 0.
struct FontMetrics {
	std::vector<float> advances;
	std::unordered_map<uint64_t, float> kerning;

	// The kerning between `left` and the `right` after it: 0 for a pair the font doesn't adjust.
	[[nodiscard]] float Kerning(const char32_t left, const char32_t right) const {
		const auto it = kerning.find(KerningPair(left, right));
		return it != kerning.end() ? it->second : 0.0F;
	}
};

// Singleton tag whose entity holds the world's default font, as its `(UseFont, font)` pair: the font for any text
// with no UseFont of its own. The pair keeps a path font alive. SetDefaultFont changes it; the engine's own font
// (Inter, built into the binary) is the default until then.
struct DefaultFont {};

// Singleton: the engine's own font, a runtime Asset made from the font built into the binary, so every world can
// measure text whatever its asset directory holds. The WebGPU Renderer draws it from the same file; the RaylibRenderer
// draws its text in raylib's built-in font, so there drawn widths of default-font text only approximate the measured.
struct EngineFont {
	flecs::entity_t font{0};
};

} // namespace engine::font
