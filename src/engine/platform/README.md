# Platform

The one seam between the engine and the outside world: window and audio. Input is data: the window's poll fills the
input module's `InputSample` (`engine/input/README.md`). Drawing is the Renderer's
(`engine/render/README.md`, "The Renderer"), and saves are the save module's (`engine/save/README.md`, "Save
slots"); the Platform presents the Canvas the Renderer draws into. Every
Raylib (and ImGui) call lives behind `platform::Platform` (ADR 0001), so game and engine logic use only its interface
and POD types (`core::Rect`, `core::Rgba`, glm).

Every world has a Platform. `EngineContext` publishes it as the `PlatformRef` singleton, which is never null, and code
reaches it with `world.get<platform::PlatformRef>().ptr`.

## Structure

| File | Purpose |
|---|---|
| `platform.hpp` | The `Platform` interface, `PlatformRef`, and the POD types its calls take (texture samplers, frame rate). |
| `raylib/raylib_backend.hpp/.cpp` | `RaylibBackend`, the windowed Platform for desktop and the web. It owns the Canvas (`raylib_canvas.hpp`), which the RaylibRenderer draws into. |
| `headless_platform.hpp` | `HeadlessPlatform`, the Platform with no window. |
| `debug_ui.hpp`, `imgui/` | The debug UI interface and its ImGui implementation (see `engine/debug/README.md`). |
| `shader_source.hpp/.cpp` | Turns a shader file into the target's GLSL: the prepended `#version`, and `#include`. |
| `gltf_materials.hpp/.cpp`, `cgltf_prefixed.hpp` | Reads glTF material flags raylib drops; the engine's prefixed cgltf copy, with `ParseGltf` / `LoadGltf` to open a file. |
| `gltf_geometry.hpp/.cpp` | Reads a glTF file's triangles on the CPU (mesh colliders, mesh Asset bounds); compiles the prefixed cgltf. |
| `gltf_clips.hpp/.cpp` | Reads a glTF file's animation clip names and durations on the CPU (animation-set Assets). |

A new pure virtual on `Platform` must be implemented by both `RaylibBackend` and `HeadlessPlatform`.

## Frame

`App::Tick` brackets each Frame: `BeginFrame()` (polls the window, applies the `CursorLock` request, opens the debug
UI's frame and returns the `InputSample`), the world's `RunFrame`, the
Renderer's one `Render` into the Canvas, then `EndFrame()`, which scales the Canvas to the window and presents it.

## Two Platforms

| | `RaylibBackend` | `HeadlessPlatform` |
|---|---|---|
| Used by | games (`main.cpp` creates it) | servers, tools, tests; an `EngineContext` created with no Platform |
| `HasWindow()` | `true` | `false` |
| `AssetDirectory()` | `<exe dir>/assets` (desktop), `/assets` (web) | the directory given at construction (default `.`) |
| Audio and window calls | real | no-ops |
| The `InputSample` | the keyboard, mouse, typed text and cursor lock | empty: nothing pressed, mouse at the origin, no lock |
| Loads (`LoadSound`, `LoadMusic`) | handles | `-1` |
| `DeltaTime()` | the measured frame time | a fixed 1/60 s |

`HasWindow()` is how code tells a world that draws from one that doesn't. Code that sets up rendering-only state
checks it: the physics module installs Jolt's debug renderer only when it's true (`engine/physics/README.md`).

## Headless worlds

A world with no window, such as a server beside a client in the same process, runs on a `HeadlessPlatform` given its
asset directory:

```cpp
engine::EngineContext server{std::make_unique<engine::platform::HeadlessPlatform>(assetDirectory)};
```

`assets::ResolveAsset` then resolves paths against that directory, so the world loads levels, mesh colliders (built
from glTF on the CPU, no GPU needed) and other files by asset path, the same strings the windowed game uses. A
headless loop passes its own measured dt to `fixed_step::RunFrame(world, dt)`, rather than reading `DeltaTime()`.
It saves nowhere until it is given a save backend: a server keeping slots on disk calls
`save::SetBackend(world, std::make_unique<save::FileSaveStore>(directory))` (`engine/save/README.md`).

Tests subclass `HeadlessPlatform` to make a few calls observable, such as a texture load that succeeds
(`tests/unit/path_asset_test.cpp`) or a Platform that claims a window (`tests/unit/two_physics_worlds_test.cpp`).
