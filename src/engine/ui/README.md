# UI Module

Data-driven 2D UI for Flecs ECS. A UI element is an entity that pairs a `UIRect` (position + size)
with one or more visual components (`Panel`, `Label`, `Button`, `ProgressBar`, `Spinner`) and/or layout/behaviour
components (`Stack`, `ScrollRect`, `Modal`, `OnClick`, `audio::SoundEffect`).

The module separates **view** (constructing the UI tree / resolving layout + building ordered draw
commands) from **presentation** (handing those commands to the Renderer in the `RenderFrame`). The build walk runs in
`PreStore` and fills the `UIDrawList` singleton, the Frame's one 2D list: scene overlays and debug overlays push onto
it in `OnUI` too (see "The 2D list" below), and one flush system draws it in `OnUIFlush`. Draw order is
a total order over `(layer, seq)`: `layer` is the inherited `UIElement.z_index` (so a `Modal`
composites above base UI), and `seq` is the tree pre-order position stamped on each pushed command.
The walk is depth-first — a parent paints before its children, and siblings paint in the parent's
`children()` order (the same traversal the layout pass uses) — so child-over-parent and intra-layer
ordering stay consistent between layout and paint. Use `UIElement.z_index` to control which elements
composite on top rather than relying on registration order.

`UIRect` brings `flecs::OrderedChildren`, so `children()` returns an element's children in the order they were added
(Flecs otherwise groups them by archetype). Paint and `Stack` layout follow that order; `z_index` still wins over it.
Known limit: a parent that already has children of several archetypes when it gets `UIRect` keeps those in archetype
order; the ones added afterward follow in order. Top-level elements (no `UIRect` parent) have no sibling order: use
`z_index`.

## Structure

- **ui_components.hpp** — Plain-data components (`UIRect`, `Panel`, `Label`, `Button`, `Slider`,
  `ProgressBar`, `Spinner`, `Stack`, `ScrollRect`, `Modal`) and pure-data singletons/tags.
- **ui_draw_list.hpp** — Deferred-render types (`UIDrawCommand`, `UIDrawList` with its `Push*`
  helpers, `SetLayer`, and `BeginClip`/`EndClip`), sorted by `(layer, seq)`.
- **ui_events.hpp** — Callback/behaviour components (`OnClick`).
- **ui_factories.hpp/cpp** — The `Create*` convenience factories + `SetDefaultClickSound`.
- **ui_systems.hpp/cpp** — Internal helpers + `RegisterUISystems` (layout/interaction/build/render).
- **ui_module.hpp/cpp** — Flecs registration (reflection, scripting) and the
  `Create*` convenience factories are now in **ui_factories.hpp/cpp** (`CreatePanel`/`Label`/`Button`/
  `ProgressBar`/`Slider`/`Spinner`/`Stack`/`ScrollRect`/`Modal`/`Prompt`).
- **ui.hpp** — Public umbrella header (re-exports every header above).

## Components

| Component        | Purpose                                                                            |
|------------------|------------------------------------------------------------------------------------|
| `UIRect`         | Screen-space position + size. **Every** UI entity carries one.                     |
| `UIElement`      | Optional `z_index` (layer) + `visible`. Inherited by descendants as a floor.       |
| `Panel`          | Filled box with optional border/rounding.                                          |
| `Image`          | A texture in the rect: fit mode, atlas sub-rect, tint, fill overlay (see "Image" below). |
| `Label`          | Text with alignment and an optional outline; vertically centred in its rect.       |
| `Button`         | Clickable; runtime `hovered`/`pressed`/`clicked` state; fires `OnClick` + sound.   |
| `Slider`         | Interactive horizontal value slider; drag the thumb; fires `on_change`.            |
| `ProgressBar`    | Determinate value bar (`value` in `[min, max]`).                                   |
| `Spinner`        | Indeterminate loading spinner (rotating dots), animated by the module.             |
| `Checkbox`       | Toggleable boolean + optional label; fires `on_change(widget, bool)`.              |
| `Radio`          | Grouped, mutually-exclusive toggle (shared `group` string); fires `on_change`.     |
| `TextInput`      | Single-line editable text; click-to-focus, caret, Backspace; Enter → `on_submit`.  |
| `TextArea`       | Multi-line editable text; Enter inserts a newline; click-to-focus, caret.          |
| `Dropdown`       | Selector with an expandable option list; fires `on_change(widget, index)`.         |
| `Stack`          | Auto-layout: positions direct UI children vertically/horizontally.                 |
| `UIAnchor`       | Anchored placement against the parent rect or canvas (resolved by `UILayout`).     |
| `ScrollRect`     | Clipped, scrollable viewport with a scrollbar (`-scroll` offset + scissor clip).   |
| `Modal`          | Dialog over a full-screen backdrop; blocks input to non-modal UI while open.       |
| `OnClick`        | `std::function<void(flecs::entity)>` handler run on a completed click.             |
| `UIFocus`        | Singleton: the text field (`TextInput`/`TextArea`) currently receiving typed text. |
| `UIClickRequest` | Tag; add it to a Button to fire its click programmatically (scripts/tests/tools).  |

Every `on_change` and `on_submit` callback receives the widget entity first, then the new value or text. Reach the world
through it (`widget.world()`), never through one captured when the widget was built: the UI systems run the callback, so
its changes must go to their stage.

## Usage

```cpp
// Imported by EngineContext after the render module:
world.import<engine::ui::UIModule>();
```

UI is treated like any other simulation, split across the standard pipeline phases: **layout** in
`PreUpdate`, **interaction/logic** in `OnUpdate` (reading input polled in `PreUpdate`, before it is reset in
`PostUpdate`), **draw-list build** in `PreStore` (the "view": walking the settled tree into ordered draw
commands), and **rendering** in `engine::ecs::OnUIFlush` (the "presentation": submitting the commands after 3D in
`OnStore` and after the `OnUI` overlays have pushed theirs, so 2D composites on top). All UI systems are untagged (run in every scene pipeline) and non-Pausable (UI
keeps working while the game is paused).

## Adding UI to an Entity

Use the factories, or compose components directly. Parent elements with `.child_of(parent)` to control layout and draw
order (children composite on top of parents).

```cpp
using namespace engine;

// A modal prompt built from Modal + Stack + Labels + Buttons.
ui::CreatePrompt(world, {cx - 200, cy - 130, 400, 240}, "Paused", "",
    {
        {.label = "Resume", .on_click = [](flecs::entity e) { e.world().remove<scene::Paused>(); }},
        {.label = "Quit",   .on_click = [](flecs::entity)   { /* ... */ }},
    });

// A scrollable list: a Stack of item buttons inside a ScrollRect.
auto scroll = ui::CreateScrollRect(world, {x, y, 260, 175});
auto list   = ui::CreateStack(world, {x, y, 260, 0},
    {.direction = ui::StackDirection::Vertical, .spacing = 6.0F, .padding = 6.0F});
list.child_of(scroll);
for (int i = 0; i < 10; ++i)
    ui::CreateButton(world, {0, 0, 0, 34}, "Item " + std::to_string(i)).child_of(list);
```

### Theming

The `UIConfig` singleton is the theme the factories build from. `CreateButton` copies `UIConfig::button`'s style,
`CreateModal` takes `modal_panel` and `modal_backdrop`, and `CreateLabel` takes `label_color`. Set it once at startup,
before any UI is built (it doesn't restyle existing widgets). Pair it with `font::SetDefaultFont` to swap the font
every UI label and button draws with, or give one widget its own font with a `(font::UseFont, font)` pair (see
`src/engine/font/README.md`).

```cpp
auto& theme = world.get_mut<ui::UIConfig>();
theme.button = {.font_size = 26.0F, .normal = coral, .border_color = navy, .roundness = 0.4F, .border_thickness = 4.0F};
theme.modal_panel = {.color = sand, .border_color = navy, .border_thickness = 5.0F, .roundness = 0.08F};
theme.label_color = navy;
font::SetDefaultFont(world, font::LoadFont(world, assets::ResolveAsset(world, "fonts/my_game/Display.ttf")));
```

> **Queued writes:** a scene's `Tick()` and a UI callback work on a stage, so component writes queue until
> the next merge. Do **not** `get_mut<>()` a component you just `set<>()` there — it will assert (`entity
> does not have component`). Pass initial state through the factory / `set<>()`, and guard per-frame
> `get_mut<>()` in `Tick()` with `has<>()`. `Load()` gets the real world and can read back what it made.

## Data Binding

`DataBinding` (ui_binding.hpp) connects a widget's natural value — `Label`/`TextInput`/`TextArea` text,
`ProgressBar`/`Slider` value, `Checkbox`/`Radio` checked, `Dropdown` selected index — to an external *data point*, so
JSON- or script-authored UI stays in sync with game state without hand-written glue.
`UIDataBindingSync` (OnUpdate) reads the source into the widget and, for editable widgets, writes edits
back. Sources (Strategy over `BindSource`):

- **Blackboard** — a key in an entity's `ai::Blackboard` (the engine's shared key-value store; this is
  an adapter, not a new registry).
- **EntityField** — a reflected member of a component on another entity, via Flecs meta (e.g. bind a
  `Label` to `Health.current`).
- **Script** — getter/setter callbacks, each given the bound widget first (`widget.world()` reaches the world).

`BindMode` is `ToUI` (read-only display), `ToSource` (push edits), or `TwoWay` (source-authoritative
until edited). Values flow through `BindingValue` (bool/number/text with conversions), so a numeric
source can drive a text `Label`. Attach via `BindToBlackboard` / `BindToEntityField` / `BindToScript`:

```cpp
auto state = world.entity("HudState"); // gains an ai::Blackboard
ui::BindToBlackboard(ui::CreateSlider(world, {x, y, 200, 24}, 0.5F, 0, 1), state, "volume");
ui::BindToBlackboard(ui::CreateProgressBar(world, {x, y + 30, 200, 18}), state, "volume", ui::BindMode::ToUI);
// Dragging the slider updates "volume"; the progress bar mirrors it — no code links the two.
```

## Image

`Image` draws a texture into its element's `UIRect`: an icon, a crosshair, a portrait. The texture is the entity's
`(ImageTexture, image)` pair (see "Textures" below); with none, or one whose file failed to load, it draws nothing.
Fields:

| Field     | Meaning                                                                                                   |
|-----------|-----------------------------------------------------------------------------------------------------------|
| `fit`     | `Stretch` (fill, distorting), `Fit` (uniform scale, letterboxed), `Fill` (uniform scale, cropped), `Tile` (1:1 texel-to-pixel repeat, what a Panel's and a Button's texture do). Default `Stretch`. |
| `source`  | Texel sub-rectangle, for an atlas cell. A zero width or height means the whole texture. `Fit` and `Fill` use its aspect ratio. |
| `tint`    | Multiplies the texels; white (the default) leaves them unchanged.                                         |

The fit mode is resolved into a source and destination rectangle when the draw list is built
(`ResolveImageRects`, `ui_image.hpp`) from the texture's size in its `assets::ImageData`, so the `TexturedRect` draw
command (which carries the image Asset) and the `RenderFrame`'s 2D list carry the final
rects and tests can assert on them headlessly. An `Image` clips under a `ScrollRect` and paints on a `Modal`'s layer
like any other element. `UIDrawList::PushTexturedRect(texture, dest, tint)`, with `texture` the image Asset's id, keeps
its tiling behavior; an overload takes an explicit `src`.

JSON: `"image": {"texture": "ui/icons.png", "fit": "fit", "source": [32, 0, 32, 32], "tint": [255, 255, 255, 255]}`
(`fit` is `stretch`, `fit`, `fill` or `tile`; `texture` resolves like Panel and Button textures). Scripts read and write
`Image` fields; `fit` is an int named by `FitMode_Stretch`, `FitMode_Fit`, `FitMode_Fill` and `FitMode_Tile`. Scripts
reach the texture with `e.GetImageTexture()` / `e.SetImageTexture(path)`.

### Textures

A UI texture is an image Asset (`engine/assets`), named by an Asset Role pair on the element, one role per use:

| Role            | Drawn by                                            | JSON                          | Scripts                                   |
|-----------------|-----------------------------------------------------|-------------------------------|-------------------------------------------|
| `PanelTexture`  | `Panel`, in place of its solid fill, tinted `color` | `"panel": {"texture": ...}`   | `GetPanelTexture` / `SetPanelTexture`     |
| `ImageTexture`  | `Image`                                             | `"image": {"texture": ...}`   | `GetImageTexture` / `SetImageTexture`     |
| `ButtonTexture` | `Button`, in place of its solid fill                | `"button": {"texture": ...}`  | `GetButtonTexture` / `SetButtonTexture`   |
| `ButtonIcon`    | `Button`, as its icon                               | `"button": {"icon": {"texture": ...}}` | `GetButtonIcon` / `SetButtonIcon` |

```cpp
assets::UsePath<ui::ImageTexture>(icon, assets::ResolveAsset(world, "ui/icons.png")); // "" removes it
panel.add<ui::PanelTexture>(assets::CreateImage(world, w, h, rgba)); // a runtime image: its maker destroys it
```

A path texture is shared and refcounted by its pairs, and freed with the last one. Its size is CPU data, so layout and
fit modes resolve headless. A file that fails to load still gets its Asset, with no pixels: the element draws as if it
had no texture.

### Fill overlay

`Image.fill` (0..1, clamped; default 1) draws `overlay_color` (default translucent black) over the unfilled part of the
image, for a cooldown, charge or loading mask. `fill_mode` picks the direction: `Vertical` fills from the bottom (the
overlay covers the top), `Horizontal` fills from the left (the overlay covers the right), `Radial` sweeps clockwise
from the top (a cooldown wheel: the overlay is the sector from the sweep edge back up to 12 o'clock). The Vertical and
Horizontal overlay is a solid `Rect` draw command over the fitted image rect; Radial is up to five `Triangle` commands
fanned from the rect's center, so it needs no shader and draws the same on desktop and WASM. Either is clipped by a
`ScrollRect` like the image. At `fill` 1 no command is emitted, so an `Image` that doesn't set `fill` draws as before. The overlay is not applied to `Button.icon`.

`fill` is the Image's bindable value, like `ProgressBar.value`: `data_binding` (or `BindToBlackboard` /
`BindToEntityField`) drives it with no game system. A cooldown icon binds to `timer::Cooldown.progress` (the elapsed
fraction, 1 when ready, written by `CooldownAdvance`) with an `entity_field` binding.

JSON: `"image": {"texture": "...", "fill": 0.4, "fill_mode": "horizontal", "overlay_color": [0, 0, 0, 160]}` and
`"data_binding": {"source": "entity_field", "component": "engine::timer::TimerModule::Cooldown", "member": "progress", "mode": "to_ui"}`
with a `binding_source` ref to the entity holding the `Cooldown`. Scripts name the modes `FillMode_Vertical` and
`FillMode_Horizontal`.

### Nine-slice

`Panel.nine_slice` and `Button.nine_slice` (a `NineSlice`: `left`, `top`, `right`, `bottom` insets in texels, plus
`tile`) draw the element's texture as a nine-slice: the four corners keep their native size, and the edges and
center stretch to fill the rest (or repeat 1:1 with `tile`, the last repeat cropped). All insets zero (the default)
leaves the texture tiling at 1:1, so existing panels and buttons draw unchanged. The pieces are plain
`TexturedRect` commands (`ForEachNineSliceRect`, `ui_image.hpp`), up to nine when stretching. A target smaller than
the insets shrinks the corners proportionally, and insets larger than the texture shrink too, so no piece has a
negative size or overdraws. A Button keeps its hover and press tint on every piece. The source is the whole texture
(there is no source rect on `Panel`/`Button`).

JSON: `"panel": {"texture": "ui/frame.png", "nine_slice": [8, 8, 8, 8]}` or
`"nine_slice": {"left": 8, "top": 8, "right": 8, "bottom": 8, "tile": true}`; the same key works on `button`.

### Button icon

`Button.icon` is an `Image` (fit, source rect, tint) drawn by the same path as a standalone `Image`, with the texture of
the button's `(ButtonIcon, image)` pair. With no pair (the default) there is no icon, and the button draws exactly as
before. `Button.icon_placement` picks the
layout:

- `Beside` (default): a square icon box the height of the padded button, left of the label, the pair centered together.
  With an empty label the icon sits alone, centered.
- `IconOnly`: the icon fills the padded inner area and the label is not drawn. Fit mode letterboxes or crops it there.

Padding and gap are 6 px. Hit-testing and the click, hover and press state still use the whole button rect.

JSON: `"button": {"label": "Go", "icon_placement": "icon_only", "icon": {"texture": "ui/icons.png", "fit": "fit",
"source": [32, 0, 32, 32], "tint": [255, 255, 255, 255]}}` (`icon_placement` is `beside` or `icon_only`). Scripts reach
the placement as an int named by `IconPlacement_Beside` / `IconPlacement_IconOnly`. `CreateButton` ignores the theme's
icon like its label.

## Authoring UI in JSON

`RegisterUILevelLoaders` registers `engine::level` loaders so a UI tree can be authored in a
`.level.json` (entity tree + `components`/`children`/`refs`). Component keys: `ui_rect`, `ui_element`,
`panel`, `image`, `label`, `button`, `progress_bar`, `slider`, `spinner`, `stack`, `scroll_rect`, `modal`,
`checkbox`, `radio`, `text_input`, `text_area`, `dropdown`, and `data_binding` (whose source entity is
wired by the `binding_source` ref). See `games/sandbox/assets/levels/ui_widgets_demo.level.json` for a bound-widget
example loaded by the title screen's "UI Demo" button.

```json
{
  "components": {
    "ui_rect": [460, 176, 360, 24],
    "slider": {"value": 50, "min": 0, "max": 100},
    "data_binding": {"source": "blackboard", "key": "volume", "mode": "two_way"}
  },
  "refs": {"binding_source": "UIDemoState"}
}
```

## Scripting

Every registered component gets `self.GetT()` / `AddT()` / `SetT()` accessors in scripts, and the getters resolve to the
host (the script entity's parent). `games/sandbox/assets/scripts/ui_demo.as` drives a
`ProgressBar` live:

```angelscript
void Tick(Entity self, float dt) {
    ProgressBar@ bar = self.GetProgressBar();   // resolves to the host progress-bar entity
    bar.value = /* ... */;                       // written straight into ECS storage
}
```

Scripts can also **build** UI via the `Create*` factory globals (`RegisterUIScriptFactories`), which take a
parent `Entity` + rect (+ widget args) and return the created `Entity` (see `games/sandbox/assets/scripts/ui_factory_demo.as`):

```angelscript
Entity panel = CreatePanel(self, 20, 20, 240, 120);
Entity ok    = CreateButton(panel, 32, 70, 160, 40, "OK");
SetOnClick(ok, @OnOk);
```

Available factory globals: `CreatePanel`, `CreateLabel`, `CreateButton`, `CreateCheckbox`, `CreateRadio`,
`CreateTextInput`, `CreateTextArea`, `CreateSlider`, `CreateProgressBar`, `CreateStack`, `CreateSpinner`.

## The 2D list

`UIDrawList` is the Frame's only 2D list: every 2D draw is a command pushed onto it, and nothing else draws in 2D. The
UI tree's commands are built in `PreStore`. Overlays drawn from outside the tree push in `OnUI` at a layer, and
`UIExtractDrawList` hands the whole list to the Renderer in `OnUIFlush`:

| Pushed by                          | Layer                     | Paints                          |
|------------------------------------|---------------------------|---------------------------------|
| a scene's `SceneBase::DrawUI`      | `ui::kSceneOverlayLayer`  | under every UI element          |
| the UI tree                        | `UIElement.z_index`       | by `z_index`, then tree order   |
| the path debug draw (pathfinding)  | `ui::kDebugOverlayLayer`  | over all of it                  |

A scene's `DrawUI` is handed the list already at its layer:

```cpp
void DrawUI(const flecs::world& world, const input::InputState&, ui::UIDrawList& list) override {
    list.PushText(std::format("Lights {}", count), 16.0F, 14.0F, 20.0F, core::colors::Title); // the default font
}
```

Other code pushes in its own `OnUI` system after `list.SetLayer(layer)`. A `Text` command takes a font Asset (`0` for
the world's default), a `TexturedRect` an image Asset.

## Driving the UI from tools

`tools/flecs-api.js` can trigger buttons over the Flecs REST API by adding the `UIClickRequest` tag:

```bash
node tools/flecs-api.js list-buttons          # id, full path, label for every Button
node tools/flecs-api.js click PlayButton       # by leaf name (resolved to #id)
node tools/flecs-api.js click "#900"           # or by raw entity id
```

## Registered Systems

Systems are distributed across phases so UI behaves like ordinary simulation:

**`PreUpdate` — layout**

- `UILayout` — top-down pass from UI roots; places each `UIAnchor` element against its parent's rect or the canvas
  (see `docs/ui.md`, "Anchoring"), then positions every `Stack`'s children (recursing so nested stacks lay out in
  one pass) before anything hit-tests against their rects.

**`OnUpdate` — interaction/logic** (reads input polled in `PreUpdate`; runs before `PostUpdate`
clears the per-frame flags)

- `UIScrollRectUpdate` — recomputes content bounds, applies mouse-wheel scroll and scrollbar-thumb drag, clamps
  `scroll`.
- `UISpinnerAnimate` — advances each `Spinner`'s rotation using `delta_time()`.
- `UIModalInteraction` — closes a `close_on_backdrop` modal when clicked outside.
- `UIButtonInteraction` — hover/press/click from the mouse (scroll-clip, visibility, and modal input-blocking aware);
  dispatches `OnClick` + plays the button's `SoundEffect`.
- `UIButtonClickRequest` — consumes `UIClickRequest` tags and fires clicks programmatically.

**`PreStore` — draw-list build** (the "view", after all `OnUpdate` mutation settles)

- `UIBuildDrawList` — walks UI roots and recurses through children in `children()` order (tree pre-order
  determines layering, plus scroll offset, `z_index` inheritance into `layer`, and clip regions), stamping each
  emitted command with `(layer, seq)`. Text is measured with `font::MeasureText` in the element's font
  (`font::FontOf`: its `UseFont`, else the world's default), and each `Text` command carries that font.

**`OnUIFlush` — extraction** (the "presentation", after the 3D extraction in `OnStore` and the overlays pushed in `OnUI`)

- `UIExtractDrawList` — sorts by `(layer, seq)`, names the default font on a `Text` command with none, and moves the
  list into `RenderFrame::canvas`, which empties it (a world with no Renderer doesn't grow it). The Renderer draws the
  commands after the 3D pass, keeping a clip stack for `ScrollRect` scissor regions. A `TexturedRect` draws the GPU
  copy of its image Asset; a `Text` command draws in its font Asset's GPU font. The WebGPU Renderer draws it where
  `font::LayoutText` places its glyphs, so it is as wide as `MeasureText` said. The RaylibRenderer draws the engine's
  own font in raylib's built-in font, so there its drawn widths only approximate the measured ones.

Button state components (`hovered`/`pressed`/`clicked`) are written in `OnUpdate` and read by the `PreStore`
build, so the draw list reflects the same-frame interaction with no lag.

Game or scripting code may also enqueue custom overlay draws through `UIDrawList`'s `Push*` helpers (call
`SetLayer` first to choose the compositing layer); anything pushed after the `PreStore` build paints above it
within the same layer.
