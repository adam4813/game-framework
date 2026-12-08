#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include <flecs.h>

#include "font_components.hpp"

namespace engine::font {

// Font module: owns font Assets (`UseFont` Asset Role), their CPU metrics, the engine's own font and the world's
// default font, and MeasureText. Import it after AssetModule.
class FontModule {
public:
	explicit FontModule(const flecs::world& world);
};

// The metrics of the TTF/OTF font in `file`, read with stb_truetype; nullopt when it isn't a font.
[[nodiscard]] std::optional<FontMetrics> ReadFontMetrics(std::span<const uint8_t> file);

// The font built into the engine binary (Inter, Latin-1 subset, SIL Open Font License): the TTF file's bytes.
[[nodiscard]] std::span<const uint8_t> EngineFontFile();

// The font Asset for the file at `path`, made on first use like assets::LoadTexture: its FontMetrics read on the CPU.
// A file that fails to load still gets its Asset, with no metrics (its text measures 0), and logs once. An empty path
// returns an invalid entity. The drawing side loads the file itself, by the Asset's AssetPath.
// `label.add<font::UseFont>(font::LoadFont(world, path))`.
[[nodiscard]] flecs::entity LoadFont(const flecs::world& world, std::string_view path);

// The world's default font: the one SetDefaultFont set, or the engine's own. Invalid in a world with no FontModule.
[[nodiscard]] flecs::entity DefaultFontOf(const flecs::world& world);

// Make `font` the font of every text with no UseFont of its own, from now on (what Platform::SetTextFont did). An
// invalid `font` puts the engine's own font back. `font::SetDefaultFont(world, font::LoadFont(world, path))`.
void SetDefaultFont(const flecs::world& world, flecs::entity font);

// The font `entity`'s text uses: its UseFont target (inherited from a prefab too), else the world's default font.
[[nodiscard]] flecs::entity FontOf(flecs::entity entity);

// The width in pixels of `text` (UTF-8) drawn at `size` pixels in the font `metrics` describe: each glyph's advance,
// plus kGlyphSpacing x size between glyphs. A '\n' starts a new line; the widest line is the width.
[[nodiscard]] float MeasureText(const FontMetrics& metrics, std::string_view text, float size);

// MeasureText with font Asset `font`, or the world's default font when `font` is invalid. 0 for a font with no
// metrics, or in a world with no FontModule. Real widths in a headless world too.
[[nodiscard]] float MeasureText(const flecs::world& world, flecs::entity font, std::string_view text, float size);

} // namespace engine::font
