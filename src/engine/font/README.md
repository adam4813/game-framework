# Font Module

The CPU font module (ADR 0012, spec #148 section 7). Fonts are **Assets** holding their metrics, read with
stb_truetype, so text measures the same in a headless world, a server world and the game. `MeasureText` is a free
function on the world, shared by UI layout and game code.

## Structure

- **font_components.hpp** — `UseFont` (the Asset Role), `FontMetrics` (advances and kerning, `KerningPair`), the
  `DefaultFont` and `EngineFont` singletons, and the shared text constants (`kGlyphSpacing`, `kLineSpacing`,
  `kRasterSize`, the measured codepoints).
- **font_module.hpp/cpp** — `FontModule`, `LoadFont`, `ReadFontFile`, `DefaultFontOf`, `SetDefaultFont`, `FontOf`,
  `LayoutText`, `MeasureText`, the `"font"` level loader, the script global and the script role methods.
- **font_atlas.hpp** — `SdfAtlas`, `SdfGlyph` and `BuildSdfAtlas`: a font's single-channel SDF atlas, what the WebGPU
  Renderer draws text from.
- **font_metrics.cpp** — `ReadFontMetrics` and `BuildSdfAtlas`, the module's one stb_truetype implementation.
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

// Or make it the font of every text with none of its own.
engine::font::SetDefaultFont(world, display);
engine::font::SetDefaultFont(world, {}); // back to the engine's own font
```

Level JSON: `"font": {"path": "fonts/x.ttf"}` on an entity points its text at that font. Scripts:
`MeasureText(e, text, size)`, `e.GetFont()`, `e.SetFont(path)`.

- **Layout and measuring.** `LayoutText` places each glyph: it advances by its font's advance width at `size` pixels
  (the height from ascent to descent), rounded down to whole pixels at `kRasterSize`, plus the font's kerning with the
  next glyph (whole pixels at `kRasterSize` too) and `kGlyphSpacing` x `size`. Text is UTF-8; printable ASCII and
  Latin-1 are measured, any other codepoint draws and measures as `'?'`. A `'\n'` starts a line `size` +
  `kLineSpacing` lower. `MeasureText` is where those glyphs end on the widest line, so drawing by `LayoutText` equals
  measuring. Kerning comes from the font's `kern` table or GPOS pair adjustments; the engine's Inter subset carries
  none.
- **The default font** is the target of the `(UseFont, font)` pair on the `DefaultFont` entity, so a path font set as
  the default stays alive. Until a game sets one it is the engine's own font, a runtime Asset (`EngineFont`).
- **A missing file** still gets its Asset, with empty metrics (its text measures 0), and logs once.
- **The drawing side** is the Renderer: it loads each font Asset (`ReadFontFile`, or `EngineFontFile` for the
  engine's own) and frees it when the Asset goes. The 2D list's text with no font names the default font
  (`UIExtractDrawList`). The WebGPU Renderer draws every font from its SDF atlas (`BuildSdfAtlas`) where `LayoutText`
  places its glyphs, so drawn text equals measured text. The RaylibRenderer draws the engine's own font in raylib's
  built-in font, whose widths only approximate the measured ones, and a game's TTF with raylib, which doesn't kern.
- **stb linkage.** raylib compiles its own stb_truetype with internal linkage; ours is `STBTT_STATIC` (and
  `STBRP_STATIC`), so the wasm link, where raylib's `stbrp_pack_rects` is global, has no duplicate symbols.

## Registered observers

- `CountUseFontUsers` / `ReleaseUseFontUsers` — the Asset Role refcount (`assets::RegisterAssetRole`).

No systems.
