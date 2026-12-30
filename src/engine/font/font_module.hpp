#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <flecs.h>

#include "font_components.hpp"

namespace engine::font {

// Font module: owns font Assets (`UseFont` Asset Role), their CPU metrics, the engine's own font and the world's
// default font, and MeasureText. Import it after AssetsModule.
class FontModule {
public:
	explicit FontModule(const flecs::world& world);
};

// The metrics of the TTF/OTF font in `file`, read with stb_truetype; nullopt when it isn't a font.
[[nodiscard]] std::optional<FontMetrics> ReadFontMetrics(std::span<const uint8_t> file);

// The bytes of the font file at `path`, as LoadFont reads it: what a Renderer builds the font's drawing from. Empty
// when it can't be read.
[[nodiscard]] std::vector<uint8_t> ReadFontFile(std::string_view path);

// The font built into the engine binary (Inter, Latin-1 subset, SIL Open Font License): the TTF file's bytes.
[[nodiscard]] std::span<const uint8_t> EngineFontFile();

// The font Asset for the file at `path`, made on first use like assets::LoadTexture: its FontMetrics read on the CPU.
// A file that fails to load still gets its Asset, with no metrics (its text measures 0), and logs once. An empty path
// returns an invalid entity. The drawing side loads the file itself, by the Asset's AssetPath.
// `label.add<font::UseFont>(font::LoadFont(world, path))`.
[[nodiscard]] flecs::entity LoadFont(const flecs::world& world, std::string_view path);

// The world's default font: the one SetDefaultFont set, or the engine's own. Invalid in a world with no FontModule.
[[nodiscard]] flecs::entity DefaultFontOf(const flecs::world& world);

// Make `font` the font of every text with no UseFont of its own, from now on. An
// invalid `font` puts the engine's own font back. `font::SetDefaultFont(world, font::LoadFont(world, path))`.
void SetDefaultFont(const flecs::world& world, flecs::entity font);

// The font `entity`'s text uses: its UseFont target (inherited from a prefab too), else the world's default font.
[[nodiscard]] flecs::entity FontOf(flecs::entity entity);

// One glyph of laid-out text: the codepoint it draws ('?' for one the font doesn't measure), its pen position (the
// left end of its advance, at the top of its line) relative to the text's top left, and its advance, in pixels.
struct PlacedGlyph {
	char32_t codepoint{0};
	float x{0.0F};
	float y{0.0F};
	float advance{0.0F};
};

// Where each glyph of `text` (UTF-8) draws at `size` pixels in the font `metrics` describe, replacing what `out`
// held. A glyph's pen moves on by its advance, the kerning with the glyph after it and kGlyphSpacing x size. A '\n'
// starts a line at the left edge, size + kLineSpacing lower; it places no glyph. Nothing for a font with no metrics.
void LayoutText(const FontMetrics& metrics, std::string_view text, float size, std::vector<PlacedGlyph>& out);

// The width in pixels of `text` (UTF-8) drawn at `size` pixels in the font `metrics` describe: where LayoutText's
// glyphs end, on the widest line, so drawn text is as wide as measured text.
[[nodiscard]] float MeasureText(const FontMetrics& metrics, std::string_view text, float size);

// MeasureText with font Asset `font`, or the world's default font when `font` is invalid. 0 for a font with no
// metrics, or in a world with no FontModule. Real widths in a headless world too.
[[nodiscard]] float MeasureText(const flecs::world& world, flecs::entity font, std::string_view text, float size);

} // namespace engine::font
