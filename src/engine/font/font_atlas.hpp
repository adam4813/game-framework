#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

// A font's glyphs as one single-channel signed distance field atlas (render phase 2, #149 section 8): what the WebGPU
// Renderer draws text from, sharp at any size. Built on the CPU from the font file with stb_truetype, so it needs no
// GPU and any Renderer can upload it. Where glyphs go is LayoutText's (font_module.hpp); the atlas only says what each
// one looks like.
namespace engine::font {

// The pixel size (ascent to descent) the atlas rasterizes glyphs at, and the texels of distance field around each
// glyph's ink. Text at other sizes scales the field, which keeps its edge sharp.
inline constexpr int kSdfSize = 48;
inline constexpr int kSdfPadding = 6;

// One glyph's texels in the atlas and where they sit. `left` and `top` place the texels' top left relative to the
// glyph's pen position (PlacedGlyph: the left end of its advance, at the top of its line), as fractions of the font
// size; the texels span width / kSdfSize x height / kSdfSize of it. A glyph with no ink (a space) has no texels.
struct SdfGlyph {
	uint16_t x{0};
	uint16_t y{0};
	uint16_t width{0};
	uint16_t height{0};
	float left{0.0F};
	float top{0.0F};
};

// A font's SDF atlas: `width` x `height` texels, one byte each, row by row from the top. A texel holds the distance to
// the glyph's edge: `edge` (0 to 1) on it, more inside, less outside, and one unit of value is `spread` texels of
// distance. `glyphs[c]` is codepoint c's, for every IsMeasured codepoint, and an empty glyph for the rest.
struct SdfAtlas {
	int width{0};
	int height{0};
	std::vector<uint8_t> pixels;
	std::vector<SdfGlyph> glyphs;
	float edge{0.0F};
	float spread{0.0F};
};

// The SDF atlas of the TTF/OTF font in `file`, every IsMeasured codepoint's glyph packed in; nullopt when it isn't a
// font. A codepoint the font has no glyph for gets the font's missing glyph, as stb_truetype draws it.
[[nodiscard]] std::optional<SdfAtlas> BuildSdfAtlas(std::span<const uint8_t> file);

} // namespace engine::font
