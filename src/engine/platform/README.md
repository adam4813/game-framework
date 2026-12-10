# Platform

What is left of the old seam between the engine and the outside world: audio and the debug UI, which leave for their
modules next (ADR 0001, spec #148). The window is `engine/window/`, saves are `engine/save/`, and drawing is the
Renderer's (`engine/render/README.md`, "The Renderer"). The folder also still holds file readers the Assets and the
Renderer use.

Every world has a Platform. `EngineContext` publishes it as the `PlatformRef` singleton, which is never null, and code
reaches it with `world.get<platform::PlatformRef>().ptr`.

## Structure

| File | Purpose |
|---|---|
| `platform.hpp` | The `Platform` interface, `PlatformRef`, and the texture sampler types. |
| `raylib/raylib_backend.hpp/.cpp` | `RaylibBackend`: audio and the debug UI for desktop and the web. Created once the `RaylibWindow` is open. |
| `headless_platform.hpp` | `HeadlessPlatform`: no-op audio and debug UI. An `EngineContext` created with no Platform gets one. |
| `debug_ui.hpp`, `imgui/`, `raylib/rl_imgui.hpp/.cpp` | The debug UI interface, its ImGui implementation and the raylib bridge (see `engine/debug/README.md`). |
| `shader_source.hpp/.cpp` | Turns a shader file into the target's GLSL: the prepended `#version`, and `#include`. |
| `gltf_materials.hpp/.cpp`, `cgltf_prefixed.hpp` | Reads glTF material flags raylib drops; the engine's prefixed cgltf copy, with `ParseGltf` / `LoadGltf` to open a file. |
| `gltf_geometry.hpp/.cpp` | Reads a glTF file's triangles on the CPU (mesh colliders, mesh Asset bounds); compiles the prefixed cgltf. |
| `gltf_clips.hpp/.cpp` | Reads a glTF file's animation clip names and durations on the CPU (animation-set Assets). |

A new pure virtual on `Platform` must be implemented by both `RaylibBackend` and `HeadlessPlatform`. Tests subclass
`HeadlessPlatform` to observe audio calls (`tests/unit/audio_play_options_test.cpp`).
