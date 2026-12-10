# Platform

What is left of the old seam between the engine and the outside world (ADR 0001, spec #148). Every concern has moved to
its own module: the window is `engine/window/`, audio `engine/audio/`, the debug UI `engine/debug/`, saves
`engine/save/`, and drawing the Renderer's (`engine/render/README.md`, "The Renderer"). `Platform` itself has no calls
left and goes next (#229). The folder still holds file readers the Assets and the Renderer use.

## Structure

| File | Purpose |
|---|---|
| `platform.hpp` | The texture sampler types, and the empty `Platform` and `PlatformRef`. |
| `headless_platform.hpp` | `HeadlessPlatform`: the empty Platform every `EngineContext` gets. |
| `raylib/raylib_image_file.cpp`, `image_file.hpp` | Decodes an image file on the CPU (texture Assets). |
| `shader_source.hpp/.cpp` | Turns a shader file into the target's GLSL: the prepended `#version`, and `#include`. |
| `gltf_materials.hpp/.cpp`, `cgltf_prefixed.hpp` | Reads glTF material flags raylib drops; the engine's prefixed cgltf copy, with `ParseGltf` / `LoadGltf` to open a file. |
| `gltf_geometry.hpp/.cpp` | Reads a glTF file's triangles on the CPU (mesh colliders, mesh Asset bounds); compiles the prefixed cgltf. |
| `gltf_clips.hpp/.cpp` | Reads a glTF file's animation clip names and durations on the CPU (animation-set Assets). |
