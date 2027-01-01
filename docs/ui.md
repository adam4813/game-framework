# UI Components

Data-driven 2D UI for Flecs. A UI element is an entity pairing a `UIRect` (position + size) with one or more visual
components (`Panel`/`Label`/`Button`/`ProgressBar`/`Slider`/`Spinner`), input widgets (`Checkbox`/`Radio`/`TextInput`/
`TextArea`/`Dropdown`) and/or layout/behaviour components (`Stack`/`ScrollRect`/`Modal`/`OnClick`/`audio::SoundEffect`).
The module splits **view** (building the UI tree into an ordered draw list in `PreStore`) from **presentation**
(submitting it in `OnUIFlush`). The list (`DrawList`) is the Frame's only 2D list: scene and debug overlays push onto
it in `OnUI` at their own layers, and nothing else draws in 2D; draw order is a total order over `(layer, seq)` — `UIElement.z_index` layer, then tree
pre-order — so children paint over parents independent of archetype/iteration order. UI can be bound to data points
(`DataBinding`) and authored from C++, JSON, or scripts.

Authoritative deep-dive: [ui/README.md](../src/engine/ui/README.md). This page is the framework-level summary; see
also [systems-reference.md](systems-reference.md#ui-srcengineuiui_modulecpp) for the system table.

## Components

| Component        | Purpose                                                                                           |
|------------------|---------------------------------------------------------------------------------------------------|
| `UIRect`         | Screen-space position + size. **Every** UI entity carries one.                                    |
| `UIElement`      | Optional `z_index` (layer) + `visible`; inherited by descendants as a floor.                      |
| `Panel`          | Filled box with optional border/rounding.                                                         |
| `Image`          | A texture in the rect: `fit` (stretch/fit/fill/tile), atlas `source` rect, `tint`. See "Image" below. |
| `Label`          | Text with alignment; vertically centred in its rect.                                              |
| `Button`         | Clickable; runtime `hovered`/`pressed`/`clicked`; fires `OnClick` + sound.                        |
| `ProgressBar`    | Determinate value bar (`value` in `[min, max]`).                                                  |
| `Slider`         | Horizontal interactive slider (`value`, `min`, `max`, `step`, `on_change`). Drag thumb to update. |
| `Spinner`        | Indeterminate loading spinner, animated by the module.                                            |
| `Checkbox`       | Toggleable boolean + optional label; fires `on_change(widget, bool)`.                             |
| `Radio`          | Grouped, mutually-exclusive toggle (shared `group` string); fires `on_change`.                    |
| `TextInput`      | Single-line editable text; click-to-focus, caret, Backspace; Enter → `on_submit`.                 |
| `TextArea`       | Multi-line editable text; Enter inserts a newline; click-to-focus, caret.                         |
| `Dropdown`       | Selector with an expandable option list; fires `on_change(widget, index)`.                        |
| `Stack`          | Auto-layout: positions direct UI children vertically/horizontally.                                |
| `UIAnchor`       | Places the element against its parent's rect (or the canvas); see below.                          |
| `ScrollRect`     | Clipped, scrollable viewport with a scrollbar.                                                    |
| `Modal`          | Dialog over a full-screen backdrop; blocks input to non-modal UI while open.                      |
| `OnClick`        | `std::function<void(flecs::entity)>` run on a completed click.                                    |
| `DataBinding`    | Binds a widget's value to a blackboard key / component field / script callback.                   |
| `UIFocus`        | Singleton: the text field currently receiving typed text.                                         |
| `UIClickRequest` | Tag; add to a Button to fire its click programmatically (scripts/tests/tools).                    |

Every `on_change` and `on_submit` callback receives the widget entity first, then the new value or text. Reach the world
through it (`widget.world()`), never through one captured when the widget was built: the UI systems run the callback, so
its changes must go to their stage.

Deferred-render types (`DrawCommand`, `DrawList` with `Push*`/`BeginClip`/`EndClip`) live in
`engine/draw2d/draw_list.hpp` (`SetLayer` sets the compositing layer); game/scripting code may enqueue custom overlay draws.

## Factories

`ui_factories.hpp` provides `Create*` convenience factories: `CreatePanel`, `CreateLabel`,
`CreateButton`, `CreateProgressBar`, `CreateSlider`, `CreateSpinner`, `CreateStack`, `CreateScrollRect`,
`CreateModal`, `CreatePrompt`, `CreateBadge` (see Badge, under Image). Parent elements with `.child_of(parent)` to control layout and draw order (children
composite on top of parents).

```cpp
using namespace engine;

ui::CreatePrompt(world, {cx - 200, cy - 130, 400, 240}, "Paused", "",
    {
        {.label = "Resume", .on_click = [](flecs::entity e){ e.world().remove<ecs::Paused>(); }},
        {.label = "Quit",   .on_click = [](flecs::entity){ /* ... */ }},
    });

auto scroll = ui::CreateScrollRect(world, {x, y, 260, 175});
auto list   = ui::CreateStack(world, {x, y, 260, 0},
    {.direction = ui::StackDirection::Vertical, .spacing = 6.0F, .padding = 6.0F});
list.child_of(scroll);
for (int i = 0; i < 10; ++i)
    ui::CreateButton(world, {0, 0, 0, 34}, "Item " + std::to_string(i)).child_of(list);
```

`ui::SetDefaultClickSound(world, path)` makes every `CreateButton` auto-attach a click
`SoundEffect`.

## Anchoring

`UIAnchor { anchor, pivot, offset }` places an element without a game-side system. `UILayout` resolves it first, before
Stack layout, against a reference rect: the parent's `UIRect` when it has one, otherwise the canvas (fixed logical size,
so a window resize never moves it). The element's size is untouched.

```
x = ref.x + anchor.x * ref.w + sign(anchor.x) * offset.x - pivot.x * rect.w     (same for y)
```

- `anchor` and `pivot` are fractions of the reference rect and of the element. A negative `pivot` component (default
  `-1`) means "same as the anchor" on that axis.
- `offset` is in pixels and moves **inward** from the anchored edge: `sign(a)` is `-1` when `a > 0.5` and `+1`
  otherwise (exactly `0.5` moves right/down), so `anchor {1, 1}, offset {12, 12}` sits 12 px in from the right and bottom edges. This differs from the plain `+ offset.x` only for `anchor > 0.5`, where the
  offset is mirrored so a positive value always means "away from the edge".
- A Stack child ignores its `UIAnchor` (the Stack owns its position). An anchored Stack is placed first, then lays out
  its children.

```json
"ui_rect": [0, 0, 400, 60],
"ui_anchor": {"anchor": [0.5, 1.0], "offset": [0, 20]}
```

Hotbar centered at the bottom: `anchor {0.5, 1}, offset {0, 20}`. Top-left row: `offset {10, 10}`. Top-center label:
`anchor {0.5, 0}`. Left-edge column: `anchor {0, 0.5}`. Bottom-right label: `anchor {1, 1}`.

## Image

`Image` draws a texture into its element's `UIRect`: an icon, a crosshair, a portrait. The texture is an image Asset
named by the entity's `(ImageTexture, image)` pair; with none, or one whose file failed to load, it draws nothing. A
Panel's and a Button's background and a Button's icon are pairs too (`PanelTexture`, `ButtonTexture`, `ButtonIcon`):
see [ui/README.md](../src/engine/ui/README.md#textures). Fields:

| Field     | Meaning                                                                                                   |
|-----------|-----------------------------------------------------------------------------------------------------------|
| `fit`     | `Stretch` (fill, distorting), `Fit` (uniform scale, letterboxed), `Fill` (uniform scale, cropped), `Tile` (1:1 texel-to-pixel repeat, what a Panel's and a Button's texture do). Default `Stretch`. |
| `source`  | Texel sub-rectangle, for an atlas cell. A zero width or height means the whole texture. `Fit` and `Fill` use its aspect ratio. |
| `tint`    | Multiplies the texels; white (the default) leaves them unchanged.                                         |

The fit mode is resolved into a source and destination rectangle when the draw list is built
(`ResolveImageRects`, `ui_image.hpp`) from the texture's size in its `assets::ImageData`, so the `TexturedRect` draw
command (which carries the image Asset) and the `RenderFrame`'s 2D list carry the final
rects and tests can assert on them headlessly. An `Image` clips under a `ScrollRect`
and paints on a `Modal`'s layer like any other element. `DrawList::PushTexturedRect(texture, dest, tint)`, with `texture` the image Asset's id, keeps its
tiling behavior; an overload takes an explicit `src`.

JSON: `"image": {"texture": "ui/icons.png", "fit": "fit", "source": [32, 0, 32, 32], "tint": [255, 255, 255, 255]}`
(`fit` is `stretch`, `fit`, `fill` or `tile`; `texture` resolves like Panel and Button textures). Scripts read and write
`Image` fields; `fit` is an int named by `FitMode_Stretch`, `FitMode_Fit`, `FitMode_Fill` and `FitMode_Tile`. The
texture is `e.GetImageTexture()` / `e.SetImageTexture(path)`.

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
### Badge

A badge is a small value chip (a stack count, a level, a charge number) pinned to a corner of its parent: a rounded
`Panel` plus a centered `Label` placed through `UIAnchor`, so it follows the parent when that moves. Put one on an
`Image` or on a `Button` with an icon.

```cpp
const auto badge = CreateBadge(world, icon, BadgeCorner::BottomRight, "0", {.size = {26, 16}, .offset = {-4, -4}});
BindToBlackboard(badge, state, "stack", BindMode::ToUI); // the text follows the value
```

`BadgeStyle` holds `size`, `offset` (inward from the corner, so a negative value overhangs the parent), `font_size`,
`color` and `text_color`. `ConfigureBadge(entity, corner, text, style)` turns an existing entity into a badge.

JSON: nest the badge entity under the icon, with a `badge` preset and the usual `data_binding`:
`"badge": {"corner": "bottom_right", "text": "0", "size": [26, 16], "offset": [-4, -4], "font_size": 12, "color": [..], "text_color": [..]}`.
`corner` is `top_left`, `top_right` (the default), `bottom_left` or `bottom_right`. `badge` is a preset, not a
component: it sets `ui_rect`, `ui_anchor`, `panel` and `label` on the entity, so don't author those beside it. The
sandbox demo level (`ui_widgets_demo.level.json`) has an example.

Not yet: nine-slice for `Panel`/`Button`, and an icon slot on `Button` (tracked as follow-ups).

## Phases

UI is treated like ordinary simulation, split across phases so there is no one-frame input lag:

- **Layout** — `UILayout` in `PreUpdate` resolves `UIAnchor` placements, then positions each `Stack`'s children (recursing into nested stacks) before
  anything hit-tests.
- **Interaction/logic** — `OnUpdate` reads input sampled in `PreUpdate` (before `PostUpdate` clears it):
  `UIScrollRectUpdate`, `UISpinnerAnimate`, `UIModalInteraction`, `UIButtonInteraction`,
  `UIButtonClickRequest`, then `UIPointerCapture` (see below).
- **Render** — `UIBuildDrawList` in `PreStore` builds the UI's commands, overlays push in `ecs::OnUI`, and
  `UIExtractDrawList` moves the list into `RenderFrame::canvas` in `ecs::OnUIFlush`, and the Renderer draws it after the
  3D pass, so 2D always composites on top.

## Pointer capture

A click on a `Button` is in the mouse input like any other, so gameplay (Build mode placing a Part) would act on it
too. The UI claims the pointer through the `input::UICapture` singleton, `{ pointer, keyboard }`:

- `UIPointerCapture` (last of the `OnUpdate` interaction systems) sets `pointer` when an interactive element is
  hovered or held (`Button`, `Slider`, `Checkbox`, `Radio`, `Dropdown`, a text field) or a `Modal` is open, from the
  hit-tests the interaction systems just ran. It also sets `keyboard` (see Keyboard capture).
- `InputPoll` honors it as it does the debug UI's capture: mouse buttons up, zero delta and scroll for gameplay, the
  position still flows. A locked cursor skips the gate.
- A press that lands while the pointer is captured latches until every button is released, so a drag that starts on a
  UI element stays with the UI and a press/release pair isn't split. A press that began in gameplay stays gameplay's
  even when dragged across a UI element.
- **One Frame of lag.** The UI pass runs after `InputPoll`, so the capture a Frame's input sees comes from the
  previous Frame's layout. It shows only when the layout moves under a still cursor: the Frame a `Modal` opens leaks
  that Frame's press to gameplay.

Since a captured press is hidden from `InputState`, the UI reads the `UIPointer` singleton: the cursor, the
`ui_click` Action and the `ui_scroll` Action, all taken before the UI's own gate (the debug UI's still applies). Gameplay reads `InputState`. Don't read `RawInput` outside UI code.

## Keyboard capture

A focused `TextInput`/`TextArea` (`UIFocus.focused`) takes the keyboard from gameplay, so typing W/A/S/D doesn't also
move a player controller:

- `UIPointerCapture` sets `UICapture.keyboard` whenever `UIFocus.focused` is a live entity. `InputPoll` then reports
  every key up, no repeats and no `TypedText` in `InputState`.
- The field edits from `RawInput`, not `InputState`: `RawInput.keys` (with `WasKeyPressed`/`WasKeyPressedOrRepeated`)
  and `RawInput.text` hold the keys and typed text before the `UICapture` gate (the debug UI's gate still applies).
  `UITextInputEdit` and `UITextAreaEdit` read them, so the field still gets typed text, Backspace and Return.
- Clicking away clears `UIFocus` in the same pass, so gameplay's keys return the next Frame. The same one Frame of
  lag as the pointer applies: the click that focuses a field leaks at most one Frame of keys. Destroying the focused
  field also frees the keyboard.

All UI systems are **untagged** (run in every scene pipeline) and **non-Pausable** (UI keeps working while the game is
paused). Button state persists between phases, so `OnUIFlush` rendering reflects the same-frame `OnUpdate` interaction.

## Queued writes

A scene's `Tick()` and a UI callback work on a stage, so component writes queue until the next merge. Do **not**
`get_mut<>()` a component you just `set<>()` there (it will assert). Pass initial state through the factory / `set<>()`,
and guard per-frame `get_mut<>()` in `Tick()` with `has<>()`. `Load()` gets the real world and can read back what it
made. See [scenes.md](scenes.md#the-queued-write-hazard-read-this-before-writing-tick).

## Scripting & tooling

Every registered component gets `self.GetT()`/`AddT()`/`SetT()` in scripts (resolving to the host);
`games/sandbox/assets/scripts/ui_demo.as` drives a `ProgressBar` live. Buttons can be triggered over the Flecs REST API by adding the
`UIClickRequest` tag:

```bash
node tools/flecs-api.js list-buttons      # id, path, label for every Button
node tools/flecs-api.js click PlayButton   # by leaf name
```
