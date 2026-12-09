# Font Module

The CPU font module (ADR 0012, spec #148 section 7). Fonts are **Assets** holding their metrics, read with
stb_truetype, so text measures the same in a headless world, a server world and the game. `MeasureText` is a free
function on the world, shared by UI layout and game code.

## Structure

- **font_components.hpp** — `UseFont` (the Asset Role), `FontMetrics`, the `DefaultFont` and `EngineFont`
  singletons, and the shared text constants (`kGlyphSpacing`, `kRasterSize`, the measured codepoints).
- **font_module.hpp/cpp** — `FontModule`, `LoadFont`, `DefaultFontOf`, `SetDefaultFont`, `FontOf`, `MeasureText`,
  the `"font"` level loader and the script globals.
- **font_metrics.cpp** — `ReadFontMetrics`, the module's one stb_truetype implementation.
- **data/** — the engine's own font, Inter (Latin-1 subset, SIL Open Font License, `OFL.txt`). CMake builds it into
  the binary (`EngineFontFile`), so every world has it whatever its asset directory holds.
- **font.hpp** — Public umbrella header.

## Usage

```cpp
// The width of a string in the world's default font, real in a headless world too.
const float w = engine::font::MeasureText(world, {}, "Play", 20.0F);

// A font file is an Asset, shared by path and freed with its last user.
const flecs::entity display = engine::font::LoadFont(world, engine::assets::ResolveAsset(world, "fonts/x.ttf"));
title.add<engine::font::UseFont>(display);              // this label's text uses it
engine::font::MeasureText(world, engine::font::FontOf(title), "Title", 48.0F);

// Or make it the font of every text with none of its own (what Platform::SetTextFont did).
engine::font::SetDefaultFont(world, display);
engine::font::SetDefaultFont(world, {}); // back to the engine's own font
```

Level JSON: `"font": {"path": "fonts/x.ttf"}` on an entity points its text at that font. Scripts:
`MeasureText(e, text, size)`, `GetFont(e)`, `SetFont(e, path)`.

- **Measuring.** A glyph advances by its font's advance width at `size` pixels (the height from ascent to descent),
  rounded down to whole pixels at `kRasterSize` as the drawing side rasterizes it, plus `kGlyphSpacing` x `size`
  between glyphs. Text is UTF-8; printable ASCII and Latin-1 are measured, any other codepoint as `'?'`. A `'\n'`
  starts a line, and the widest line is the width. No kerning yet (render phase 2).
- **The default font** is the target of the `(UseFont, font)` pair on the `DefaultFont` entity, so a path font set as
  the default stays alive. Until a game sets one it is the engine's own font, a runtime Asset (`EngineFont`).
- **A missing file** still gets its Asset, with empty metrics (its text measures 0), and logs once.
- **The drawing side** is the Renderer: it loads each font Asset that has a file and frees it when the Asset goes. The
  2D list's text with no font names the default font (`UIExtractDrawList`). The engine's own font has no file, so the
  RaylibRenderer draws its text in raylib's built-in font: those drawn widths only approximate the measured ones until the render swap. A game's
  TTF is loaded by both, so they agree.
- **stb linkage.** raylib compiles its own stb_truetype with internal linkage; ours is `STBTT_STATIC` (and
  `STBRP_STATIC`), so the wasm link, where raylib's `stbrp_pack_rects` is global, has no duplicate symbols.

## Registered observers

- `CountUseFontUsers` / `ReleaseUseFontUsers` — the Asset Role refcount (`assets::RegisterAssetRole`).

No systems.
