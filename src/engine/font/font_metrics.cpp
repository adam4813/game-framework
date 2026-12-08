// The font module's one stb_truetype implementation. raylib compiles its own copy with internal linkage; ours is
// static too (STBTT_STATIC), and STBRP_STATIC keeps a rect packer from clashing with the global stbrp_pack_rects
// raylib's wasm library exports.
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#define STBRP_STATIC
#include <stb_truetype.h>

#include <cmath>

#include "font_module.hpp"

namespace engine::font {

std::optional<FontMetrics> ReadFontMetrics(const std::span<const uint8_t> file) {
	if (file.empty()) {
		return std::nullopt;
	}
	stbtt_fontinfo info{};
	const int offset = stbtt_GetFontOffsetForIndex(file.data(), 0);
	if (offset < 0 || stbtt_InitFont(&info, file.data(), offset) == 0) {
		return std::nullopt;
	}
	// As the drawing side rasterizes: the size is the pixel height from ascent to descent, and an advance is whole
	// pixels at kRasterSize.
	const float scale = stbtt_ScaleForPixelHeight(&info, static_cast<float>(kRasterSize));
	FontMetrics metrics;
	metrics.advances.assign(kLastCodepoint + 1, 0.0F);
	for (char32_t c = kFirstCodepoint; c <= kLastCodepoint; ++c) {
		if (!IsMeasured(c)) {
			continue;
		}
		int advance = 0;
		stbtt_GetCodepointHMetrics(&info, static_cast<int>(c), &advance, nullptr);
		metrics.advances[c] = std::floor(static_cast<float>(advance) * scale) / static_cast<float>(kRasterSize);
	}
	return metrics;
}

} // namespace engine::font
