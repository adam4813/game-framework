# Input Module

Manages keyboard and mouse input state for the engine, exposing input data through a Flecs ECS singleton.

Input has no backend (ADR 0001). The window's per-Frame poll fills the `InputSample` singleton, and `InputPoll` copies it
into the singletons the UI and gameplay read:

```text
window poll (App::Tick) -> InputSample -> InputPoll -> RawInput (the UI) and InputState, TypedText (gameplay)
game -> CursorLock{wanted} -> window poll -> InputSample::cursor_locked
```

## Components

### `InputSample` (Singleton)

One Frame's input as the window read it, with no gate or edge detection: `keys_down` and `key_presses` (bitsets by
`KeyCode`; a press or an OS auto-repeat), `left_down` / `right_down` / `middle_down`, `position`, `delta`, `raw_delta`,
`wheel`, `text` and `cursor_locked`. A headless world's sample stays empty. A test drives input by writing it before
each `fixed_step::RunFrame`; it keeps its value until it is written again.

### `CursorLock` (Singleton)

`{ wanted }`: the game's request for the cursor lock (see "Cursor lock" below).

### `InputState` (Singleton)

The main input singleton that contains the complete input state for the current frame. `InputPoll` fills it.

```cpp
struct InputState {
	std::array<KeyState, 512> keys;  // All 512 possible key states
	MouseState mouse;                 // Mouse and button states
};
```

### `KeyState`

Represents the state of a single key:

- `pressed` - Key was pressed this frame (transition from up → down)
- `state` - Current key state (down/up)
- `current` - Current frame state (redundant with state, for compatibility)

### `MouseState`

Represents mouse input:

- `left`, `right`, `middle` - Button states (KeyState)
- `window_position` - Mouse position in Canvas pixels
- `relative` - Mouse motion this frame in canvas pixels, so a given hand movement scales with the window.
- `raw_relative` - The same motion in window pixels, unaffected by canvas scale. Use it for look input.
- `view` - View-space coordinates (populated by camera system if needed)
- `scroll` - Scroll wheel delta (cleared each frame)

### `UICapture` (Singleton)

`{ pointer, keyboard }`: the input the UI claimed on its last interaction pass (see [UI](../../../docs/ui.md#pointer-capture)).
`InputPoll` withholds claimed input from `InputState` the way it does for the debug UI:

- `pointer` - mouse buttons up, zero `relative` and `scroll`; `window_position` still flows. Set by the UI while a
  control is hovered or held or a `Modal` is open. A press that lands while set stays captured until every button is
  released (`pointer_latched`, InputPoll's own state). Skipped while the cursor is locked.
- `keyboard` - every key up, no repeats and no `TypedText`. Set by the UI while a text field is focused (`UIFocus`).
  The field edits from `RawInput`, which this doesn't gate.

One Frame of lag: the UI fills it after `InputPoll` ran, so `InputPoll` reads the previous Frame's value.

### `RawInput` (Singleton)

`{ keys, mouse, text }`: the keys, mouse and typed text before the `UICapture` gate (the debug UI's gate still applies).
The UI reads its own clicks, drags and editing keys (Backspace, Return) and typed text from it, since what it captured
is hidden from `InputState`. `keys` has `WasKeyPressed`/`WasKeyPressedOrRepeated`. Gameplay reads `InputState`.

### Tag: `InputEnabled`

Can be used to filter systems that should only run when input is available.

### `KeyOverride` (Singleton)

Keys held from outside the window. `held` is a space-separated list of KeyCode names (`"D LeftShift"`); `InputPoll`
treats each as physically held, so game code sees an ordinary press. The Remote API drives the keyboard through it
(`node tools/flecs-api.js press-keys "D LeftShift" 400`). Unknown names are logged and ignored.

## Action Map

Gameplay reads named **Actions** ("move", "confirm"), not keys. A Game declares its Actions and their **Bindings** in one
JSON asset and loads it, usually in its module's constructor:

```cpp
input::LoadActions(world, "input/actions.json"); // games/<name>/assets/input/actions.json
```

```json
{
  "actions": {
    "move": {
      "kind": "axis2d",
      "magnitude": "clamp",
      "bindings": [
        { "up": "W", "down": "S", "left": "A", "right": "D" },
        { "up": "Up", "down": "Down", "left": "Left", "right": "Right" }
      ]
    },
    "turn": { "kind": "axis1d", "bindings": [{ "negative": "Q", "positive": "E" }] },
    "confirm": { "kind": "button", "bindings": [{ "key": "Return" }, { "mouse": "left" }] }
  }
}
```

| `kind` | Binding | Value |
| --- | --- | --- |
| `button` | `{ "key" }` or `{ "mouse": "left" / "right" / "middle" }` | `down`, `pressed`, `released` |
| `axis1d` | `{ "negative", "positive" }` | `axis.x`, -1 to 1 |
| | `{ "mouse": "wheel" }` | `axis.x`, notches this Frame, up is positive |
| `axis2d` | `{ "up", "down", "left", "right" }` | `axis`, right is +x and up is +y |
| | `{ "mouse": "motion" }` | `axis`, window pixels moved this Frame (looking around) |
| | `{ "mouse": "canvas_motion" }` | `axis`, Canvas pixels moved this Frame (dragging) |
| | `{ "mouse": "wheel" }` | `axis`, notches this Frame, both ways |

- Keys are KeyCode names (below). An axis Binding may leave directions out.
- Bindings for one direction combine by max, so W and Up together give 1. Opposite directions cancel.
- `magnitude` (`axis2d` only) scales the combined vector: `clamp` (default) to a length of at most 1, `normalize` to
  exactly 1 when nonzero, `raw` not at all, so a diagonal is about 1.41 long.
- **Keys give a level, the mouse an amount.** A key's axis stays at 1 while it is held, so scale it by the Frame's time.
  Motion and the wheel give what moved this Frame, so don't. An optional `"scale"` multiplies it, and it is added after
  `magnitude`, unclamped. In a FixedStep system every Tick of the Frame would apply it again: read it per Frame.
- `"trigger"` says how often a held Action is `pressed`: `"single"` (default) once, `"repeat"` again after
  `"repeat_delay"` seconds (0.4) and then every `"repeat_interval"` (0.06). A repeating axis also starts over, at once,
  when its direction changes. The timing is the Action's, not the OS key repeat's.
- One key may drive several Actions; all of them fire.
- An unknown key, kind, magnitude or trigger, or a Binding that doesn't fit its Action's kind, is logged and skipped (an
  unknown magnitude falls back to `clamp`, a trigger to `single`), and the rest loads. An Action name can't contain `.` or `:`.
- Loading again replaces the whole map. `LoadActions` needs the real world, not a stage.

### Reading an Action

```cpp
const auto move = input::GetAction(it.stage(), "move");       // script: GetAction("move")
if (input::GetAction(it.stage(), "confirm").pressed) { ... }
```

Each Action is an entity, `engine::input::actions::<name>`, with an `Action` (kind and magnitude) and an `ActionValue`:
`down` (a held Button, or a nonzero axis), `pressed`, `released` and `axis`. `pressed` and `released` last one Frame, and
a repeating Action is `pressed` again on each repeat.
Input the UI or the debug UI captured never reaches an Action, and Actions read the same while paused.

### Reacting to an Action

`ActionPressed` and `ActionReleased` are raised on the Action's entity whenever `pressed` or `released` is set, repeats
included, whether its Bindings or an `ActionOverride` caused it:

```cpp
// One Action, for as long as its entity lives
input::FindAction(world, "confirm").observe<input::ActionPressed>([] { ... });

// Every Action, for as long as the scene lives
world.observer<const input::Action>()
	.event<input::ActionPressed>()
	.each([](const flecs::entity action, const input::Action&) { /* action.name() */ })
	.child_of(sceneRoot_);
```

- Observers run once all of the Frame's Actions are evaluated, before the Ticks. They may change the world, and
  `GetAction` in them reads this Frame's values.
- They run while paused too, as Actions do. An observer that shouldn't checks `ecs::Paused`.
- A scene's observers are children of its root, so they end with it. `observe()` ties one to the Action's entity
  instead, which outlives the scene but not the next `LoadActions`.
- Poll `GetAction` for axes and held Buttons, and in FixedStep systems, where every Tick of the Frame sees the edge.
  Scripts poll too.

### The engine's Actions

Every map also holds the engine's own Actions, loaded or not:

| Action | Default | Does |
| --- | --- | --- |
| `debug_draw` (`kDebugDrawAction`) | F3 | Toggles the debug overlays: physics shapes, paths |
| `ui_click` (`kUiClickAction`) | left mouse button | Presses the button, slider or field under the pointer |
| `ui_scroll` (`kUiScrollAction`) | wheel | Scrolls the list under the pointer |

Rebind one with `SetBindings`, or list it in the asset with only its `bindings`. `GetMapBindings` includes them. The
`ui_*` Actions read the input before the UI's own capture, so they work over a button, where gameplay's Actions don't.
`UICapture` withholds the mouse from gameplay, not a key: if `ui_click` is bound to a key, gameplay sees that key too.

### When to read raw input

Last resort. `InputState` is for what an Action can't say: where the pointer is (`mouse.window_position`). Typed text is
the UI's (`TypedText`). `GameInput.GamesReadActions` fails when a game's code reads keys, buttons or mouse movement itself.

### Overriding an Action

Tests and the Remote API set an `ActionOverride` on the Action's entity instead of pressing keys. While it is there, its
`down` and `axis` replace what the Bindings say, exactly as given (`axis` isn't scaled and doesn't imply `down`).
`pressed` and `released` follow changes in `down`. Removing it hands the Action back to its Bindings, with a `released`
if that leaves it up.

```cpp
input::FindAction(world, "move").set<input::ActionOverride>({.down = true, .axis = {1.0F, 0.0F}});
```

```bash
node tools/flecs-api.js set engine.input.InputModule.ActionOverride '{"down":true}' engine.input.actions.confirm
node tools/flecs-api.js remove engine.input.actions.confirm engine.input.InputModule.ActionOverride
```

### Rebinding

```cpp
input::SetBindings(world, "confirm", {{input::KeyBinding{input::KeyCode::Space}}}); // from the next Frame
input::ResetBindings(world, "confirm");                                             // back to the asset's

const nlohmann::json saved = input::GetMapBindings(world);                     // every Action's Bindings
input::SetMapBindings(world, saved.get<input::ActionMapBindings>());           // and back
```

`ActionBindings` (one Action's list) and `ActionMapBindings` (the map's) convert to and from JSON in the asset's shape:
the map writes `{ "actions": { "confirm": { "bindings": [...] } } }`. The engine saves nothing itself. Restoring skips
Actions the map no longer has and leaves Actions the save doesn't name alone.

## Key Codes

Common key codes are defined in `engine::input::KeyCode` namespace. Data files name keys by the constant's name (`W`,
`Key0`, `Up`, `LeftShift`); `KeyCodeFromName` (`key_names.hpp`) resolves one, and `KeyNames()` lists them all.

### Letter and Number Keys

```cpp
KeyCode::A, KeyCode::B, ... KeyCode::Z
KeyCode::Key0, KeyCode::Key1, ... KeyCode::Key9
```

### Symbol Keys

```cpp
KeyCode::Minus, KeyCode::Equals, KeyCode::LeftBracket, KeyCode::RightBracket
KeyCode::Backslash, KeyCode::Semicolon, KeyCode::Apostrophe
KeyCode::Comma, KeyCode::Period, KeyCode::Slash, KeyCode::Grave
```

### Arrow Keys

```cpp
KeyCode::Up, KeyCode::Down, KeyCode::Left, KeyCode::Right
```

### Navigation Keys

```cpp
KeyCode::Home, KeyCode::End, KeyCode::PageUp, KeyCode::PageDown
KeyCode::Insert, KeyCode::Delete
```

### Function Keys

```cpp
KeyCode::F1 through KeyCode::F12
```

### Numpad Keys

```cpp
KeyCode::NumPad0 through KeyCode::NumPad9
KeyCode::NumPadMultiply, KeyCode::NumPadAdd, KeyCode::NumPadSubtract
KeyCode::NumPadDecimal, KeyCode::NumPadDivide, KeyCode::NumPadEnter
```

### Modifier Keys

```cpp
KeyCode::LeftCtrl, KeyCode::RightCtrl
KeyCode::LeftShift, KeyCode::RightShift
KeyCode::LeftAlt, KeyCode::RightAlt
KeyCode::LeftCmd, KeyCode::RightCmd
```

### Lock Keys

```cpp
KeyCode::CapsLock, KeyCode::NumLock, KeyCode::ScrollLock
```

### Special Keys

```cpp
KeyCode::Space, KeyCode::Tab, KeyCode::Return, KeyCode::Escape
KeyCode::Backspace, KeyCode::Delete, KeyCode::Pause, KeyCode::PrintScreen
```

## Systems

### `InputPoll` (OnLoad, FrameSample)

Runs first in the Frame, before the Frame's Ticks (it carries `ecs::FrameSample`, so `fixed_step::RunFrame` runs it
and a Frame pipeline never does), so every Tick and the rest of the Frame see this Frame's input. A game can still act
on it in `PostLoad` or `PreUpdate`. Copies the `InputSample` into the InputState singleton.

**What it does:**

- Updates key states from the sample
- Updates mouse button states
- Tracks "pressed" events (transitions from up to down)
- Updates mouse position and delta
- Updates scroll wheel state
- Fills `RawInput` and applies `UICapture` to `InputState` (above)
- Withholds what `DebugUiCapture` claims from both. The debug module writes it just before, so input doesn't know the
  debug UI

### `ActionEvaluate` (OnLoad, FrameSample)

Runs right after `InputPoll` and writes every Action's `ActionValue` from its `ActionOverride`, or from its Bindings and
the gated `InputState`, and raises `ActionPressed` and `ActionReleased` ("Action Map" above).

### Cursor lock

`world.set<input::CursorLock>({.wanted = true})` (script: `SetCursorLock(true)`) asks the window to hide and capture the
cursor for mouselook; `{.wanted = false}` frees it. Nothing locks it by default. The window applies the request at its
next poll and reports the lock it actually holds in `InputSample::cursor_locked` (script: `IsCursorLocked()`).

While locked, `mouse.relative` (canvas-scaled) and `mouse.raw_relative` (window pixels) carry unbounded relative motion,
and the mouse gates of the debug UI and `UICapture` are skipped, so buttons, delta and scroll flow even with a panel
open under the hidden cursor.

Read `cursor_locked` rather than assuming the request held: a browser grants the lock only on a user gesture and drops
it on Esc. While `wanted` stays true the window asks again on the next mouse press (off the debug UI), so a game that
opens a menu when the lock goes sets `wanted` to false. On the web, Firefox may
defer the lock to the next click.

Working example: `games/sandbox/src/game/lights_scene.cpp` (`Mouselook`).

### `InputResetFrameState` (PostUpdate)

Runs after game logic. Clears frame-state flags so they don't persist into the next frame.

**What it clears:**

- Key `pressed` flags (only set when key transitions from up to down)
- Mouse button `pressed` flags
- Mouse scroll values

## Usage Example

```cpp
// Check if a key is currently held down
bool is_down = world.get<InputState>().keys[KeyCode::W].state;

// Check if a key was pressed this frame
bool just_pressed = world.get<InputState>().keys[KeyCode::Space].pressed;

// Get mouse position
auto& input = world.get<InputState>();
float mouse_x = input.mouse.window_position.x;
float mouse_y = input.mouse.window_position.y;

// Check mouse button
bool left_click = input.mouse.left.pressed;

// Get mouse scroll
float scroll_y = input.mouse.scroll.y;
```

## What a window adapter does

Its poll (`IWindow::Poll`, see `engine/window/README.md`) is handed the `CursorLock` and returns an `InputSample`: map the
library's key codes to `KeyCode`, report the mouse in Canvas pixels (`position`, `delta`) and its movement in window
pixels too (`raw_delta`), leave out the keys the engine reserves (the debug UI toggle), and report the lock the OS or
browser actually holds.

## Integration

Create the module in your ECS world initialization:

```cpp
flecs::world world;
// ... other modules ...
engine::input::InputModule input_module(world);
```

The input state will be automatically populated each frame by the InputPoll system.
