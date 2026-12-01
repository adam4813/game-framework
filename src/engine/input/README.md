# Input Module

Manages keyboard and mouse input state for the engine, exposing input data through a Flecs ECS singleton.

## Components

### `InputState` (Singleton)

The main input singleton that contains the complete input state for the current frame. Populated by the platform layer.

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
- `window_position` - Mouse position in window coordinates
- `relative` - Mouse motion this frame in canvas pixels, so a given hand movement scales with the window.
- `raw_relative` - The same motion in window pixels, unaffected by canvas scale. Use it for look input (`Platform::MouseDeltaRaw()`; 0 on headless).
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

Keys held from outside the platform. `held` is a space-separated list of KeyCode names (`"D LeftShift"`); `InputPoll`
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
on it in `PostLoad` or `PreUpdate`. Polls input from the platform layer and updates the InputState singleton with current
keyboard and mouse state.

**What it does:**

- Updates key states from platform
- Updates mouse button states
- Tracks "pressed" events (transitions from up to down)
- Updates mouse position and delta
- Updates scroll wheel state
- Fills `RawInput` and applies `UICapture` to `InputState` (above)

**Cursor lock:** `Platform::SetCursorLocked(bool)` hides and captures the cursor for mouselook, and `IsCursorLocked()`
reports it. Nothing locks it by default. While locked, `mouse.relative` carries relative motion (canvas-scaled) and
the debug UI's mouse-capture gate is skipped, so buttons, delta and scroll flow even with a panel open under the hidden
cursor. Check `IsCursorLocked()` rather than assuming: the browser drops the lock on Esc. Web caveats: raylib keeps
only the last `mousemove` per frame, and Firefox may defer the lock to the next click.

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

## Platform Requirements

The InputModule expects the platform layer to implement:

- `IsKeyDown(int key_code)` - Returns true if key is held down
- `IsMouseButtonDown(int button)` - Returns true if mouse button is held (0=left, 1=right, 2=middle)
- `GetMousePosition()` - Returns (x, y) in window coordinates
- `MouseDelta()` / `MouseDeltaRaw()` - (dx, dy) relative movement, canvas-scaled / in window pixels
- `GetMouseWheel()` - Returns (scroll_x, scroll_y)

## Integration

Create the module in your ECS world initialization:

```cpp
flecs::world world;
// ... other modules ...
engine::input::InputModule input_module(world);
```

The input state will be automatically populated each frame by the InputPoll system.
