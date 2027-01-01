# The Engine Library Is Headless, and Presentation Is a Library on Top

`engine_lib` holds everything a world needs to run and links no window, GPU, ImGui or sound device.
`engine_presentation` adds those and `RunApp`. A Dedicated Server links only the first, so it starts on a machine with
no display or graphics libraries.

The two are one source tree, split by CMake source lists: `engine_presentation` takes `app/run_app.cpp`, `gfx/` less
`gfx/shaders/` (which assets and render data include), `render/webgpu/`, `window/sdl/`, `debug/imgui/` and
`audio/miniaudio/`. The seams of ADR 0001 are the boundary: a headless world runs on the null Window, audio and debug UI
and has no Renderer, and `RunApp` puts the real ones in.

## Considered options

- **One library**: works today, because a static library adds only the code a program uses. Rejected because one stray
  call would put Dawn or SDL3 into every Server unnoticed.
- **A new `engine_headless` under a complete `engine_lib`**: rejected, since each game with a Server would have to
  repoint its own library.

## Consequences

- `setup_game_target` links `engine_presentation`, which links `engine_lib`, so a game's CMake doesn't change.
- A test that uses the GPU, SDL, ImGui or miniaudio links `engine_presentation` itself. The rest link `engine_lib`
  alone, which is the guard.
- A stray call compiles, because vcpkg's headers share one folder. It fails when a headless program or test that reaches
  it is linked.
