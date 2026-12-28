// The font module's one stb_truetype implementation. raylib compiles its own copy with internal linkage; ours is
// static too (STBTT_STATIC), and STBRP_STATIC keeps a rect packer from clashing with the global stbrp_pack_rects
// raylib's wasm library exports.
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#define STBRP_STATIC
#include <stb_truetype.h>

#include <algorithm>
#include <array>
#include <cmath>

#include "font_atlas.hpp"
#include "font_module.hpp"

namespace engine::font {

namespace {

// The SDF atlas's width in texels; its height is what its glyphs fill. Wide enough for Latin-1 in a few rows.
constexpr int kAtlasWidth = 1024;
// The empty texels between two glyphs, so a bilinear sample at a glyph's border never reads its neighbor.
constexpr int kGlyphGap = 1;
// The field's value on a glyph's edge, out of 255: the middle, so the padding holds as much outside as inside.
constexpr unsigned char kEdgeValue = 128;

// The font in `file`, or false when it isn't one.
bool InitFont(const std::span<const uint8_t> file, stbtt_fontinfo& info) {
	if (file.empty()) {
		return false;
	}
	const int offset = stbtt_GetFontOffsetForIndex(file.data(), 0);
	return offset >= 0 && stbtt_InitFont(&info, file.data(), offset) != 0;
}

} // namespace

std::optional<SdfAtlas> BuildSdfAtlas(const std::span<const uint8_t> file) {
	stbtt_fontinfo info{};
	if (!InitFont(file, info)) {
		return std::nullopt;
	}
	const float scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(kSdfSize));
	int ascent = 0;
	stbtt_GetFontVMetrics(&info, &ascent, nullptr, nullptr);
	const float baseline = static_cast<float>(ascent) * scale; // below the top of a line, in texels
	// A value falls from kEdgeValue on the edge to 0 kSdfPadding texels outside it.
	const float value_per_texel = static_cast<float>(kEdgeValue) / static_cast<float>(kSdfPadding);

	SdfAtlas atlas;
	atlas.width = kAtlasWidth;
	atlas.glyphs.assign(kLastCodepoint + 1, SdfGlyph{});
	atlas.edge = static_cast<float>(kEdgeValue) / 255.0F;
	atlas.spread = 255.0F / value_per_texel;

	// Shelf packing in codepoint order: glyphs fill a row left to right, and a row is as tall as its tallest glyph.
	int x = kGlyphGap;
	int y = kGlyphGap;
	int row_height = 0;
	for (const char32_t c : kMeasuredCodepoints) {
		int width = 0;
		int height = 0;
		int left = 0;
		int top = 0;
		unsigned char* field = stbtt_GetCodepointSDF(
			&info,
			scale,
			static_cast<int>(c),
			kSdfPadding,
			kEdgeValue,
			value_per_texel,
			&width,
			&height,
			&left,
			&top
		);
		if (field == nullptr) {
			continue; // no ink
		}
		if (x + width + kGlyphGap > kAtlasWidth) {
			x = kGlyphGap;
			y += row_height + kGlyphGap;
			row_height = 0;
		}
		const int rows = y + height + kGlyphGap;
		if (rows > atlas.height) {
			atlas.height = rows;
			atlas.pixels.resize(static_cast<size_t>(kAtlasWidth) * static_cast<size_t>(rows), 0);
		}
		for (int row = 0; row < height; ++row) {
			std::copy_n(
				field + static_cast<ptrdiff_t>(row) * width,
				width,
				atlas.pixels.begin() + static_cast<ptrdiff_t>(y + row) * kAtlasWidth + x
			);
		}
		stbtt_FreeSDF(field, nullptr);
		atlas.glyphs[c] = {
			.x = static_cast<uint16_t>(x),
			.y = static_cast<uint16_t>(y),
			.width = static_cast<uint16_t>(width),
			.height = static_cast<uint16_t>(height),
			.left = static_cast<float>(left) / static_cast<float>(kSdfSize),
			.top = (baseline + static_cast<float>(top)) / static_cast<float>(kSdfSize),
		};
		x += width + kGlyphGap;
		row_height = std::max(row_height, height);
	}
	return atlas;
}

std::optional<FontMetrics> ReadFontMetrics(const std::span<const uint8_t> file) {
	stbtt_fontinfo info{};
	if (!InitFont(file, info)) {
		return std::nullopt;
	}
	// As the drawing side rasterizes: the size is the pixel height from ascent to descent, and an advance is whole
	// pixels at kRasterSize.
	const float scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(kRasterSize));
	FontMetrics metrics;
	metrics.advances.assign(kLastCodepoint + 1, 0.0F);
	std::array<int, kMeasuredCodepoints.size()> glyphs{};
	for (size_t i = 0; i < kMeasuredCodepoints.size(); ++i) {
		const char32_t c = kMeasuredCodepoints[i];
		glyphs[i] = stbtt_FindGlyphIndex(&info, static_cast<int>(c));
		int advance = 0;
		stbtt_GetGlyphHMetrics(&info, glyphs[i], &advance, nullptr);
		metrics.advances[c] = std::floor(static_cast<float>(advance) * scale) / static_cast<float>(kRasterSize);
	}
	// Kerning (the kern table or GPOS pair adjustments) in whole pixels at kRasterSize too, every measured pair.
	for (size_t left = 0; left < glyphs.size(); ++left) {
		for (size_t right = 0; right < glyphs.size(); ++right) {
			const int kern = stbtt_GetGlyphKernAdvance(&info, glyphs[left], glyphs[right]);
			const float pixels = std::round(static_cast<float>(kern) * scale);
			if (pixels != 0.0F) {
				metrics.kerning[KerningPair(kMeasuredCodepoints[left], kMeasuredCodepoints[right])] =
					pixels / static_cast<float>(kRasterSize);
			}
		}
	}
	return metrics;
}

} // namespace engine::font
