# Window

The surface a game is shown in and its link to the OS (ADR 0001): its size, fullscreen, how Frames are paced, the event
poll, and showing the Canvas the Renderer drew. Games read and write data; only the engine touches the `Window` class.

## Structure

| File | Purpose |
|---|---|
| `window_components.hpp` | The singletons, the events and `WindowRef`. |
| `window_backend.hpp` | `Window`, the interface. The base class is the null adapter a headless world runs on. |
| `window_poll.hpp/.cpp` | `PollWindow`: applies the settings, polls, stores the result, raises the events. |
| `window_module.hpp/.cpp` | Registration, reflection and script globals. |
| `raylib/raylib_window.hpp/.cpp` | `RaylibWindow`, the window for desktop and the web. |
| `raylib/raylib_imgui_input.hpp/.cpp` | Feeds the poll's mouse, keys and text to ImGui (`engine/debug/README.md`). |
| `raylib/raylib_canvas.hpp` | The Canvas texture the `RaylibWindow` and the `RaylibRenderer` share. |
| `canvas_fit.hpp` | `FitCanvas`: where the Canvas lands in a window in whole pixels, the one scale and offset the WebGPU Renderer draws through and the mouse maps back through. |
| `sdl/sdl_window.hpp/.cpp` | `SdlWindow`, the window of the WebGPU build (`ENGINE_RENDERER=webgpu`), on SDL3. |
| `sdl/sdl_input.hpp/.cpp` | `SdlInput`: SDL's events as the `InputSample`. |

## Reading

```cpp
const auto& canvas = world.get<window::Canvas>();      // width, height: fixed when the window opens
const auto& clock = world.get<window::FrameClock>();   // dt, time, fps
const auto path = assets::ResolveAsset(world, "x.png"); // against window::AssetRoot
```

A system's own time is `it.delta_time()`. `WindowState` holds the window's size in pixels and whether it has the focus.

## Settings

```cpp
world.get_mut<window::WindowSettings>().fullscreen = true;
world.get_mut<window::WindowSettings>().frame_rate = {.mode = window::FrameRateMode::Capped, .cap = 144};
```

The window applies what changed at its next poll. `WindowSettings` is what the game asked for, not what the window
holds: in a browser the player can leave fullscreen with Esc, and a request made outside a click or key press (a saved
setting, at load) takes effect at the next click.

## Events

`WindowResized`, `FocusChanged`, `CursorLockChanged` and `CloseRequested` are raised after the poll and before the
Frame's systems, on the `WindowState` singleton, which already holds the new values:

```cpp
world.observer<const window::WindowState>("PauseOnFocusLoss")
	.event<window::FocusChanged>()
	.each([](flecs::iter& it, size_t, const window::WindowState&) {
		if (!it.param<window::FocusChanged>()->focused) { /* pause */ }
	})
	.child_of(sceneRoot); // optional: listen in this scene only
```

Take the iterator by non-const reference: `param()` isn't const.

A minimized desktop window runs no Frames (raylib waits for it to be restored), so what happens meanwhile is raised
afterward: a close from the taskbar waits for the restore, and focus lost and regained in between isn't reported.

## Quitting

The main loop ends after a Frame that leaves `QuitRequest::wanted` true. A game sets it to quit. When the player closes
the window, the poll sets it and raises `CloseRequested`; a handler can save and let the game go, or keep it open:

```cpp
world.observer<const window::WindowState>("ConfirmQuit")
	.event<window::CloseRequested>()
	.each([](flecs::iter& it, size_t, const window::WindowState&) {
		it.stage().get_mut<window::QuitRequest>().wanted = false; // stay open; "Yes" in the dialog sets it to true
		OpenQuitDialog(it.stage());
	});
```

A browser raises no `CloseRequested`, and `QuitRequest` does nothing there.

## Headless worlds

An `EngineContext` created with no Window gets the null one, so every singleton is readable with no setup: a 1280 by 720
Canvas, a clock fixed at 1/60 s a Frame, and the asset root `.`. Give it another asset directory or Canvas size:

```cpp
auto window = std::make_unique<engine::window::Window>(assetDirectory);
window->Init(640, 360, "");
engine::EngineContext server{std::move(window)};
```

A headless loop passes its own measured dt to `fixed_step::RunFrame(world, dt)`. A test that needs the window to do
something subclasses `Window` and overrides `Poll` (`tests/unit/window_test.cpp`).

## The WebGPU build's window

With `ENGINE_RENDERER=webgpu`, `RunApp` opens an `SdlWindow` instead of the `RaylibWindow`; game code doesn't change.
It reads keys by their place on the keyboard (SDL scancodes), as raylib does, and keeps typed text to printable ASCII.
It owns the window's graphics surface (`gfx::Surface`, made by `AttachGpu`): the WebGPU Renderer draws into it and
`Present` shows it. On macOS the surface is the layer of a Metal view the window makes once (`SDL_Metal_CreateView`) and
keeps, so a new GPU after a device loss draws into the same view. VSync waits for the display; Capped and Uncapped show
each Frame at once, and on desktop Capped sleeps until the next Frame is due. In a browser the page's animation frame paces every mode. On desktop `Ask` and
`ShowError` put a message box over the window (`SDL_ShowMessageBox`): `RunApp` uses them when the PC has no usable GPU
(`src/engine/gfx/README.md`, "Start-up").

On the web, SDL reports the pointer lock it asked for rather than the one the browser holds, so the window asks the
browser, and turns SDL's relative mode off when the browser drops the lock (SDL would otherwise drop every mouse
motion). Fullscreen goes straight to the browser after checking the page may use it. SDL notices a device pixel ratio
change only on a page resize, so the poll raises one when the ratio changes alone. `tools/wasm_webgpu.js` sizes the
canvas with CSS so SDL follows the page, and asks for the GPU device before `main` (`src/engine/gfx/README.md`).

Known gaps: SDL takes the browser's key shortcuts (F5, F12) on the web; there is no web IME; on Linux, vcpkg's SDL3
has no XInput2, so X11 has no cursor lock.

## Ownership

`EngineContext` owns the Window, outside the world, and destroys the world, the Renderer and the Window in that order.
`WindowRef` is the world's non-owning handle.
