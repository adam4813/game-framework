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
