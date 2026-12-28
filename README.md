# Game Framework — C++23 / Raylib / Flecs 4.x ECS

A small, data-driven game engine built on **Flecs 4.x** (ECS), **Raylib** (window, input and rendering), **miniaudio**
(audio), **Jolt** (physics), **AngelScript** (scripting), and **nlohmann_json** (data). Everything is a module that
registers into a single Flecs world; game behavior is expressed as **components + systems + data**, not hardcoded
branches.

- **Cross-platform**: Desktop (Windows/macOS/Linux) and WebAssembly
- **Modular architecture**: Each subsystem (scene, assets, audio, input, physics, render, UI, etc.) is a Flecs module
- **Data-driven**: Game content lives in JSON configs, not C++ branches
- **ECS-first**: Composition over inheritance, systems over virtual methods

## Quick Start

### Prerequisites

You need:

- **CMake** 3.30+
- **Ninja** build system
- **VCPKG** for dependency management (minimum version: `2f42d24513a18cc81fdbd99ccd74a3cc5dae93bb`)
- **EMSDK** 4.0.10+ for WebAssembly builds (optional for desktop-only)

### Installation

#### 1. Set up VCPKG

VCPKG manages C++ dependencies (Raylib, Flecs, Jolt, etc.).

```bash
# Clone VCPKG if you haven't already
git clone https://github.com/Microsoft/vcpkg.git
cd vcpkg
./bootstrap-vcpkg.sh  # macOS/Linux: ./bootstrap-vcpkg.sh

# Set the environment variable to point to your VCPKG installation
export VCPKG_ROOT=/path/to/vcpkg  # or setx VCPKG_ROOT on Windows
```

The project uses VCPKG baseline hash `2f42d24513a18cc81fdbd99ccd74a3cc5dae93bb`. The baseline is specified in
`vcpkg.json` and ensures reproducible dependency versions across builds.

#### 2. Set up EMSDK (for WebAssembly builds only)

If you plan to build for the web, install Emscripten SDK:

```bash
# Clone EMSDK
git clone https://github.com/emscripten-core/emsdk.git
cd emsdk
./emsdk install 4.0.10
./emsdk activate 4.0.10

# Set the environment variable
export EMSDK=/path/to/emsdk  # or setx EMSDK on Windows
```

Verify the installation:

```bash
emcc --version
```

### Building

All builds use CMake presets. Make sure `VCPKG_ROOT` (and `EMSDK` for web builds) are set in your environment.

#### Desktop Build

```bash
# Configure for Desktop
cmake --preset desktop -B build/desktop

# Build release
cmake --build --preset desktop-release
# or debug
cmake --build --preset desktop-debug
```

Each Game Target under `games/` (the Sandbox is `games/sandbox`) builds to
`build/desktop/games/<name>/Release/<name>`, e.g. `build/desktop/games/sandbox/Release/sandbox`. Swap `Release` for
`Debug` in debug builds.

Unit tests (engine and every Game Target) use the `desktop-test` preset. Locally it builds and runs them all; CI splits
them by label (`engine`, and each game's name):

```bash
cmake --preset desktop-test
cmake --build --preset desktop-test-release
ctest --preset desktop-test-release
```

#### macOS Intel (x86_64) Toolchain

Apple's Command Line Tools compiler (Apple clang 14) and the macOS 13.2 system libc++ are too old for the C++23 features
the engine uses (`std::format`, `std::source_location`, `std::views::values`). The working setup is:

- **Compiler:** LLVM 20 from MacPorts. The official LLVM GitHub releases we checked (16 to 18) didn't include Intel
  macOS builds.
  ```bash
  sudo port install clang-20
  ```
- **C++ wrapper:** MacPorts' clang-20 needs its own libc++, because the system libc++ lacks the float `std::to_chars`
  that `<format>` uses. Save this as `~/.local/bin/clang++-llvm20` and make it executable (`chmod +x`):
  ```bash
  #!/bin/sh
  L=/opt/local/libexec/llvm-20/lib
  exec /opt/local/bin/clang++-mp-20 -D_LIBCPP_DISABLE_AVAILABILITY -nostdlib++ "$@" -L$L/libc++ -lc++ \
    -Wl,-rpath,$L/libc++ -Wl,-rpath,$L/libunwind -Wl,-rpath,$L/libc++abi
  ```
- **Other tools:** `pkg-config` (glfw3 needs it; build it from source or install it), plus CMake and Ninja
  (`pip install --user cmake ninja`).
- **Archiver:** link `ar` and `ranlib` in `~/.local/bin` to `llvm-ar-mp-20` and `llvm-ranlib-mp-20`, so CMake finds
  LLVM 20's archive tools.

Then use the `macos-intel` presets, which set the toolchain for you, so no `export`s are needed:

```bash
cmake --preset macos-intel                   # configures build/desktop
cmake --build --preset macos-intel-release   # or macos-intel-debug

cmake --preset macos-intel-test              # configures build/desktop-test
cmake --build --preset macos-intel-test-release
ctest --preset macos-intel-test-release
```

The presets (only listed on macOS) set this environment and cache variable:

| Setting                      | Value                                                            | Why                                                                                                                                                                                                                 |
|------------------------------|------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `VCPKG_ROOT`                 | `$HOME/vcpkg`                                                    | Where vcpkg is cloned.                                                                                                                                                                                              |
| `CC` / `CXX`                 | `/opt/local/bin/clang-mp-20` / `$HOME/.local/bin/clang++-llvm20` | LLVM 20 and the libc++ wrapper above. vcpkg builds the dependencies with the same compilers.                                                                                                                        |
| `CXXFLAGS`                   | `-DAS_MAX_PORTABILITY`                                           | AngelScript skips the x64 inline-asm call path that clang 20 rejects. It must be an environment variable so vcpkg's angelscript port sees it. Script-to-C++ calls get slower, and the AngelScript API is unchanged. |
| `CMAKE_CXX_SCAN_FOR_MODULES` | `OFF`                                                            | CMake's module scan doesn't use the wrapper's libc++ headers.                                                                                                                                                       |

The test presets also set `CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE=PRE_TEST`, so `ctest` lists each exe's tests instead
of the build. macOS scans every new exe at its first launch, and a parallel build launching many at once goes past
CMake's 5 s limit. The first `ctest` after a build is slow for the same reason.

- Plain `desktop` presets in a shell without these variables pick up whatever `CC`/`CXX` the shell has, and the engine
  fails to compile with errors like `no type named 'sort' in namespace 'std::ranges'`. Use the `macos-intel` presets.
- Changing compilers means a clean `build/desktop` (and `build/desktop-test`).
- Tracy is excluded on macOS in `vcpkg.json` (`"platform": "!emscripten & !osx"`), because its GUI profiler does not
  build with this toolchain. The `desktop-profile` preset therefore doesn't configure on macOS. Windows and Linux keep
  Tracy.

`setup-cpp` can install LLVM for CI, but its LLVM download on Intel macOS fetches an ARM64 archive that won't run here.
Use the MacPorts route above on Intel Macs.

#### WebAssembly Build

```bash
# Configure for WASM
cmake --preset wasm -B build/wasm

# Build release
cmake --build --preset wasm-release
# or debug
cmake --build --preset wasm-debug
```

The web build needs **WebGL 2** (ADR 0009): the link flags in `cmake/GameTarget.cmake` ask for it, and the overlay triplet
`triplets/wasm32-emscripten.cmake`, which the `wasm` preset turns on, builds raylib for OpenGL ES 3. A game with its own
WASM preset sets `VCPKG_OVERLAY_TRIPLETS` to the framework's `triplets/` folder too. In a browser without WebGL 2 the
page (`tools/wasm_shell.html`) says so instead of starting the game.

#### WebGPU renderer (in progress)

The WebGPU renderer (render phase 2, #149) is being built beside raylib, which stays the default until the swap. The CMake
option `ENGINE_RENDERER=raylib|webgpu` picks one; `webgpu` needs the vcpkg manifest feature of the same name, which
brings in Dawn (D3D12 on Windows, Vulkan on Linux, Metal on macOS; emdawnwebgpu on the web), SDL3 and imgui's WebGPU
and SDL3 bindings. Two presets set both:

```bash
cmake --preset desktop-test-webgpu              # configures build/desktop-test-webgpu
cmake --build --preset desktop-test-webgpu-release
ctest --preset desktop-test-webgpu-release

cmake --preset wasm-webgpu                      # configures build/wasm-webgpu
cmake --build --preset wasm-webgpu-release
```

On an Intel Mac, use `macos-intel-test-webgpu` and `macos-intel-test-webgpu-release` in place of the desktop pair.

- **Dawn builds Release only.** `triplets/x64-windows.cmake`, `x64-linux.cmake`, `x64-osx.cmake` and `arm64-osx.cmake`
  shadow vcpkg's triplets of those names (`vcpkg.json`'s `overlay-triplets` turns them on for every preset) and set
  `VCPKG_BUILD_TYPE release` for the `dawn` port; `x64-windows-perf` does the same. A cold Dawn build takes a few
  minutes locally and about 16 on CI.
- **macOS is supported on Intel**, checked by hand (CI's macOS leg is ARM): macOS 13.2, the 13.3 SDK and an AMD Radeon Pro
  5300M. The 13.3 SDK lacks three names Dawn uses, so `triplets/dawn_macos_sdk13.h` defines them for the `dawn` port.
- **DLLs on Windows**: `engine_copy_webgpu_runtime(<target>)` (`cmake/WebGpuRuntime.cmake`) copies `dxcompiler.dll` and
  `dxil.dll` beside an exe, and Release Dawn's `webgpu_dawn.dll` and `abseil_dll.dll` into a Debug folder.
  `setup_game_target` calls it; an engine test that starts Dawn passes `WEBGPU_RUNTIME` to `add_engine_test`.
- **Engine code includes `webgpu/webgpu.h` and `webgpu/webgpu_cpp.h` only**, never `dawn/native/*`.
- CI's engine workflow builds a WebGPU leg beside each raylib one (Windows and Linux tests, the wasm link); the games
  stay on raylib until the swap. Its macOS leg is WebGPU only, on an ARM runner with the plain `desktop-test-webgpu`
  preset and Xcode's compiler, and skips the goldens.

#### Adding a dependency

1. Add the port to `vcpkg.json` `dependencies` (and bump `overrides` only if the baseline's version breaks the engine).
2. Link it in `GAME_LINK_LIBS` in `CMakeLists.txt` when the port ships a CMake package (`find_package`).
3. A header-only port with no CMake package (`cgltf`) is just `#include`d: vcpkg's include directory is already on the
   path. Define its `*_IMPLEMENTATION` macro in exactly one engine `.cpp`. Raylib compiles its own copy of cgltf, and
   the two clashed at link time in the **wasm** build only (desktop linked fine), so build the `wasm` preset before
   calling a header-only dependency done. `src/engine/assets/cgltf_prefixed.hpp` holds the symbol-prefix workaround:
   include it, not `<cgltf.h>`
   (`gltf_importer.cpp` defines the implementation).

### Running

#### Desktop

Simply run the built executable:

```bash
./build/desktop/games/sandbox/Release/sandbox
```

For Debug builds:

```bash
./build/desktop/games/sandbox/Debug/sandbox
```

A Game Target runs the same way, e.g. `./build/desktop/games/<name>/Release/<name>`.

#### WebAssembly

Use `emrun` to serve the WASM build locally. The `--hostname` and `--serve_after_close` flags are important for proper
isolation and server cleanup:

```bash
# From the project root:
emrun ./build/wasm/games/sandbox/Release/sandbox.html --hostname localhost --serve_after_close
```

This launches a local HTTP server at `http://localhost:8080`, and serves the game. The `--serve_after_close` flag
ensures the server continues running after the browser window is closed, which is useful for debugging. To stop the
server, press `Ctrl+C` in the terminal.

For Debug builds:

```bash
emrun ./build/wasm/games/sandbox/Debug/sandbox.html --hostname localhost --serve_after_close
```

A Game Target's page is at `build/wasm/games/<name>/Release/<name>.html`.

## Documentation

Start with the **framework reference** in the `docs/` folder:

| Document                                                   | Purpose                                               |
|------------------------------------------------------------|-------------------------------------------------------|
| **[docs/README.md](docs/README.md)**                       | Overview and module map — start here                  |
| **[docs/architecture.md](docs/architecture.md)**           | `EngineContext`, frame loop, phases, pause model      |
| **[docs/ecs-components.md](docs/ecs-components.md)**       | Core ECS patterns, components, singletons, tags       |
| **[docs/scenes.md](docs/scenes.md)**                       | Scene lifecycle, registration, queued-write hazard    |
| **[docs/systems-reference.md](docs/systems-reference.md)** | Every system and observer, by module                  |
| **[docs/scripting-api.md](docs/scripting-api.md)**         | AngelScript integration, component accessors, globals |
| **[docs/ui.md](docs/ui.md)**                               | Data-driven UI components, layout, interaction        |
| **[docs/render-migration.md](docs/render-migration.md)**   | Render rework API changes, old form to new            |

Each engine module (e.g., `src/engine/physics/`) includes a `README.md` with deep-dive details.

## Project Structure

The engine is organized into **modules** under `src/engine/`, each providing a specific subsystem (physics, rendering,
UI, etc.). For a detailed breakdown of the directory structure, component catalogs, and system organization, see
**[docs/README.md](docs/README.md)**.

Quick reference:

- `src/engine/engine_context.cpp` — bootstraps all modules in dependency order
- `src/engine/app/` — frame loop and startup
- `games/sandbox/` — the Sandbox: engine demonstration scenes
- `games/<name>/` — one Game Target per game (its own `CMakeLists.txt`, `src/`, `tests/`, `assets/`, spec and ADRs)
- `assets/` — content shared by every Game Target (JSON configs, models, textures, sounds). A game's own
  `games/<name>/assets/` is layered over it at build time, so both resolve under the same runtime asset
  directory; `setup_game_target(<target> ROOT_ASSETS shaders config)` copies only those root folders
- WASM shell: every Game Target uses the Framework's `tools/wasm_shell.html`, found from `cmake/GameTarget.cmake`, so it
  works when the Framework is fetched into a game. `setup_game_target(<target> SHELL_FILE <file>)`
  swaps in the game's own page (relative paths start at the game's folder);
  keep a `#canvas` element and the `{{{ SCRIPT }}}` placeholder.
- `build/` — build output (generated, git-ignored)
- `tools/` — build and debugging utilities (e.g., Flecs scripting, CI helpers)
- `docs/` — **[framework documentation](docs/README.md)** (start here for architecture details)

## Including Engine Headers in Game Code

Game code (scenes, entities, game-specific systems) can include a single centralized header to access all engine APIs:

```cpp
#include "engine/engine.hpp"  // Includes all engine modules, components, and singletons
```

This header consolidates the engine's public API. The one-way dependency is maintained (engine files never include game
files), making it safe and efficient for prototyping. See `src/engine/engine.hpp` for the definition.

## Key Concepts

### Data-Driven Design

Game content (levels, UI, behavior) lives in JSON files, not C++ code. Adding a new weapon, level, or NPC means writing
JSON, not branching C++.

### ECS Architecture

- **Components** are plain data structs (no logic)
- **Systems** are stateless functions that query components
- **Singletons** (via `world.get<T>()`) hold global state (assets, input, RNG)
- **Tags** are zero-size structs for filtering (e.g., scene membership, pausability)
- **Observers** respond to component additions/removals without polling

### Modular Subsystems

Each engine feature (physics, rendering, audio, UI) is a **Flecs module**—a self-contained set of components, systems,
and singletons. Import order is fixed (`src/engine/engine_context.cpp`) to ensure dependencies are initialized in the
right order.

### Phases

The frame is split into six phases:

1. **PreUpdate** — poll inputs, lay out UI
2. **OnUpdate** — advance simulation, physics, timers, scripts, debug UI panels
3. **OnStore** — render 3D
4. **OnUI** — render 2D overlays
5. **OnDebugUI** — render the ImGui debug UI on top (see `src/engine/debug/README.md`)
6. **PostUpdate** — clear per-frame state

Systems specify their phase with `.kind(phase)`. This ensures deterministic, lag-free interaction (input is sampled
before interaction systems run, before PostUpdate clears it).

### Pausing

Pausing is **data**, not a branch in every system. Systems that should pause carry the `Pausable` tag. The scene module
toggles pause by switching the active pipeline (one that includes `Pausable` systems, one that doesn't).

### Backends

Library calls live in adapters behind the module they serve: `window::Window`, `render::Renderer`,
`debug::IDebugUiBackend` and `audio::IAudioBackend`. Game code never calls Raylib or miniaudio: it reads and writes data such as
`window::Canvas` and `window::WindowSettings` (`src/engine/window/README.md`), and calls module functions such as
`audio::PlaySound`.

### Transform and WorldTransform

The engine has a strict separation between **authored** and **computed** transforms:

- **Author `Transform`** — this holds local position, rotation, and scale. Always set this when creating entities.
- **Never hand-write `WorldTransform`** — this is world-space data computed from `Transform` by the engine. The
  `TransformSeedWorldTransform` observer seeds it whenever `Transform` is set, then `TransformPropagation` (for
  parented entities) or the physics backend (for dynamic bodies) keeps it in sync.

```cpp
// ✓ Correct: author Transform
e.set<ecs::Transform>({.position = {1.0, 0.0, 0.0}});

// ✗ Wrong: never hand-write WorldTransform after initialization
e.set<ecs::WorldTransform>({/* ... */});  // Will be overwritten by propagation/physics
```

This prevents out-of-phase sync bugs (e.g., a stale cached camera matrix or a physics body left stranded after a
transform change). See `docs/architecture.md` for details.

### Entity Relationships and Linkage

First-class entity relationships allow data-driven composition without hardcoding dependencies:

- **`RenderWith(renderable → material)`** — a renderable links to its material entity via this relationship, which can
  be authored as a nested child with `"link": "render_with"` in JSON.
- **`LookAt(camera → target)`** — a camera aims at a target entity via this relationship, which can be authored with
  `"refs": { "look_at": "TargetName" }` in JSON.

See `docs/architecture.md` and the module READMEs (`render/`, `level/`) for examples.

## Building from Scratch

If you're starting a new game:

1. **Read the framework docs** — start with `docs/README.md` and `docs/architecture.md`
2. **Familiarize with the ECS** — study `docs/ecs-components.md` and existing module READMEs
3. **Add your Game Target** — create `games/<name>/` (`CMakeLists.txt` calling
   `project(<target> VERSION ...)` and `setup_game_target(<target>)`, a top-level module that registers scenes,
   `tests/` with an `add_<target>_test` helper that adds each test to a `<target>_tests` target and the `<target>`
   CTest label, optionally `assets/`). `<target>` is a CMake name, so `games/signal-room/` declares
   `signal_room`; the root `CMakeLists.txt` picks up every `games/*/CMakeLists.txt` on its own, except a folder
   holding `OUT_OF_BUILD.md`, which the build and CI skip until the file is deleted. A test
   harness that presses keys sets the `KeyOverride` singleton (`src/engine/input/README.md`) rather than writing
   `InputState`, which `InputPoll` overwrites every frame
4. **Use the scripting API** — wire up AngelScript bindings for fast iteration (`docs/scripting-api.md`)
5. **Define your data** — game-specific content goes in JSON configs under `games/<name>/assets/`; content
   more than one game uses goes under the root `assets/`

## Scene Equivalence Test

The `tests/scene_equivalence/` target verifies that a scene authored in JSON, scripting, and C++ all produce **identical
ECS component values**. It is the primary regression guard for the engine — run it whenever you add a new
module or change a component's structure.

### Build and Run

```powershell
# Build (desktop-only; a test configure, since it builds its world on the tests/support EngineWorld fixture):
cmake --preset desktop-test
cmake --build --preset desktop-test-release --target scene_equivalence_test

# Run from the project root (output lands in scene_test_output/):
.\build\desktop-test\tests\scene_equivalence\Release\scene_equivalence_test.exe scene_test_output
```

Passing output lands in `scene_test_output/`:

| File              | Contents                                  |
|-------------------|-------------------------------------------|
| `world_json.json` | Serialized scene (JSON path)              |
| `world_as.json`   | Serialized scene (AngelScript path)       |
| `world_cpp.json`  | Serialized scene (C++ path)               |
| `diff_table.txt`  | 4-column property diff: JSON \| AS \| C++ |

The test exits 0 when all properties match across all three paths, and 1 on any mismatch.

### Committing Results

The output files in `scene_test_output/` are committed to the repository. Running the test after changes and committing
the updated outputs makes regressions visible in code review — a diff that unexpectedly changes
`scene_test_output/diff_table.txt` is a signal that component authoring parity was broken.

### Coverage Catalog

See **[tests/scene_equivalence/COMPONENT_COVERAGE.md](tests/scene_equivalence/COMPONENT_COVERAGE.md)** for the full
component coverage table, known bugs, and the adding-a-new-module checklist.

## Testing Workflows Locally

GitHub Actions workflows can be tested locally using **`act`**, which simulates the CI/CD environment on your machine.

### Installing `act`

Visit the [official installation guide](https://nektosact.com/installation/index.html) for your OS. Quick reference:

**macOS (Homebrew):**

```bash
brew install act
```

**Windows (Chocolatey):**

```bash
choco install act-cli
```

**Linux (from binary):**

```bash
curl --proto '=https' --tlsv1.2 -sSf https://raw.githubusercontent.com/nektos/act/master/install.sh | sudo bash
```

### Prerequisites for `act`

- **Docker** must be installed and running (acts uses containers to simulate runners)
- Run `docker --version` to verify installation

### Testing the Build Workflow

The engine workflow (`build.yml`) builds only the engine: its `test` job builds `engine_tests` and runs the `engine`
CTest label on Windows and Linux, and its `wasm-link` job links `engine_wasm_link` (`tests/wasm_link/`) under
Emscripten. Each Game Target, its own tests and its artifacts are `build-games.yml`'s.

```bash
# Desktop engine tests on your current OS (simulates that OS's runner)
act push -j test

# Dry-run to see what would execute
act push -j test --dry-run

# Linux only
act push -j test --matrix os:ubuntu-latest

# WASM link check
act push -j wasm-link
```

Multiple matrix jobs can be tested by specifying the `--matrix` flag multiple times.

### Testing the Deploy Workflow

Test the GitHub Pages deployment workflow (WASM build + upload):

```bash
# Test deploy to Pages (simulates main branch push)
act push -b main -j build-and-deploy

# Dry-run to see what would execute
act push -b main -j build-and-deploy --dry-run
```

### Important Notes

- **Docker required** — `act` runs jobs inside containers
- **Slow first run** — Initial builds take longer (dependencies compile)
- **No artifact upload** — Artifacts build locally but don't upload to GitHub
- **Resource-intensive** — VCPKG dependencies take time to build; allocate 30+ minutes for full build
- **Cache** — `act` doesn't persist Docker layer caches between runs, but subsequent builds within the same run are
  faster

### Debugging `act`

If a workflow fails:

```bash
# Verbose output
act push -j build -v

# Use specific Docker image (useful if default doesn't match your setup)
act push -j build -P ubuntu-latest=ghcr.io/catthehacker/ubuntu:full-latest

# Keep Docker container after run (inspect logs manually)
act push -j build --reuse
```

## Debugging

### Flecs Remote API

The Flecs REST API (on desktop only; not supported in browsers) runs at `localhost:27750` and lets you inspect the live
ECS state:

- **Explorer**: https://flecs.dev/explorer — query entities, components, systems in real-time
- **Script helper**: `tools/flecs-api.js` — Node.js CLI for switching scenes, listing entities, etc.

Example:

```bash
# List all scenes and their active state
node tools/flecs-api.js list-scenes

# Switch to the "Game" scene
node tools/flecs-api.js switch-scene Game
```

### Debug Drawing

Held-down keys trigger debug features (check `src/engine/input/` for which keys). Physics debug rendering, entity
outlines, and profiler stats are all behind debug-only systems.

## Profiling

The project ships two complementary profiling tools: a **live Tracy integration** for frame-accurate timeline
tracing, and a **JSONL telemetry log** that records per-system timing trends over time for analysis in a browser.

### Profiling Build

A dedicated preset enables both tools simultaneously with `RelWithDebInfo` (optimised timings, full stack traces):

```bash
cmake --preset desktop-profile
cmake --build --preset desktop-profile-relwithdebinfo
```

What the profiling preset enables:

- **`ENABLE_TRACY=ON`** — Flecs OS API hooks feed every system/observer into Tracy zones automatically; explicit
  zones wrap the window's poll and present and the Renderer's passes; draw-call and instance counts
  are emitted as live `TracyPlot` graphs.
- **`ENABLE_PROFILE_LOGGING=ON`** — `stats-telemetry.jsonl` is created and written from frame 1 (no in-game
  toggle needed).

Both options can also be used independently with the normal desktop build by passing `-DENABLE_TRACY=ON` or
`-DENABLE_PROFILE_LOGGING=ON` to CMake. Tracy also needs `-DVCPKG_MANIFEST_FEATURES=profiling`: only the `profiling`
manifest feature installs it, so CI and the other presets skip building the Tracy profiler and its dependencies.

### Tracy Frame Profiler

[Tracy](https://github.com/wolfpld/tracy) is a real-time frame profiler. It shows the exact timeline of every Flecs
system and observer, plus the outer render calls, so you can spot hitches at frame granularity.

#### Setup

1. Download or build the **Tracy capture app** from the
   [Tracy releases page](https://github.com/wolfpld/tracy/releases). The profiling build connects to it over TCP.
2. Start the Tracy capture app — it listens on port **8086** by default.
3. Launch the profiling build of the game. Tracy connects automatically on startup.

> **Note:** The Flecs perf-trace hooks (`perf_trace_push_`/`pop_`) require Flecs to be compiled with
> `FLECS_PERF_TRACE` defined. The `desktop-profile` preset handles this automatically via the custom vcpkg triplet
> `triplets/x64-windows-perf.cmake`, which adds `-DFLECS_PERF_TRACE` to the compiler flags for all vcpkg packages.
> The first configure with this preset rebuilds vcpkg packages into a separate ABI slot (`x64-windows-perf`), so
> standard `desktop` builds are unaffected.

#### What you get

| Zone                          | Description                                              |
|-------------------------------|----------------------------------------------------------|
| All Flecs systems + observers | Automatic via `perf_trace_push_`/`pop_` OS API hooks     |
| `Window::Poll`                | The window's event poll and the Frame's input            |
| `Window::Present`             | GPU present — the dominant frame-time contributor        |
| `Renderer::Render`            | The whole Frame's drawing                                |
| `Renderer::SyncAssets`        | Uploading new and newer Assets, freeing gone ones        |
| `Renderer::Lighting`          | The light clusters' build and upload                     |
| `Renderer::Batch`             | Batch grouping + instanced draw calls                    |
| `Renderer::Canvas`            | The 2D list                                              |
| `draw_calls` plot             | Live draw-call count per frame (graph in Tracy timeline) |
| `instances` plot              | Live instanced-primitive count per frame                 |

`FrameMark` is emitted after `PostTick()` so Tracy's frame boundaries include deferred tasks.

### System Stats Overlay (In-Game)

Press **`** (backtick) in any scene to show the debug UI; its **System Stats** panel shows:

- The world's per-frame totals: frame, system, merge and observer-emit time, and observer runs, each with a graph of
  the last 120 samples, so a merge spike stands out at a glance. Merge time is where the observers that deferred
  commands fire run, which no system row includes
- FPS, render draw calls, instance count, and batch CPU times
- A sortable table of Flecs systems under collapsible module rollups: rolling-average ms, matched entities, and a
  sparkline of the window. Times are colored by severity (white = steady, orange = variable, red = spiking), and a
  module's total takes its worst system's color

The **"Record telemetry"** checkbox at the top of the panel writes `stats-telemetry.jsonl` to the working directory (the
build output folder). The profiling preset starts recording automatically from frame 1. Sampling lives in the profiling
module (`profiling::SystemStats`), not the panel, so recording works in builds without the debug UI
(`ENABLE_DEBUG_UI=OFF`). It runs only while the panel is open, telemetry is recording, or a profiler takes the plots.

### Stats Viewer

`tools/stats-viewer.html` is a self-contained browser viewer for the JSONL telemetry. Open it directly from disk
to review a past run, or serve the build output folder over HTTP for live auto-refresh.

#### Past-run review (no server needed)

Open `tools/stats-viewer.html` in a browser and use the **File** picker to load `stats-telemetry.jsonl`.

#### Live refresh during a profiling session

The JSONL file lives in the build output folder. Serve that folder over HTTP, then point the viewer at it:

```powershell
# PowerShell — serve the profiling build output
cd build/desktop-profile/RelWithDebInfo
npx http-server -p 8000 --cors
```

Then open `tools/stats-viewer.html`, paste `http://localhost:8000/stats-telemetry.jsonl` into the URL field, and
tick **auto-refresh 1s**.

> **Node.js required** for `npx http-server`. Alternatively: `python -m http.server 8000` from the same folder
> (no CORS header, so only works for same-origin — use `npx http-server` for the auto-refresh URL mode).

#### What the viewer shows

| Panel                  | Description                                                                                 |
|------------------------|---------------------------------------------------------------------------------------------|
| **ms over time**       | Rolling per-system timing; click ⤢ to expand full-screen                                    |
| **Entities over time** | Matched entity count per system — compare with the ms chart to see if cost scales with work |
| **Hotspots table**     | Sortable; includes **ms / 1k entities** (per-entity cost — the key scaling metric)          |
| **Drill-down**         | Click any table row → side-by-side ms + entities time series for that system                |

Use the sidebar to select which systems are plotted; **Top 8** picks the 8 highest-max-ms systems.

---

## Dependencies

All dependencies are managed by VCPKG and specified in `vcpkg.json`:

- **raylib** — Window, input, rendering (built without its audio, from the overlay port `vcpkg-ports/raylib`)
- **miniaudio** — Audio playback and mixing
- **flecs** — Entity-Component-System framework
- **joltphysics** — Physics simulation (desktop; omitted for WASM due to size)
- **glm** — Math library
- **stb** — Image/font utilities, Ogg Vorbis decoding
- **imgui** — Debug UI toolkit (from the overlay port `vcpkg-ports/imgui`, which keeps Dawn trimmed)
- **dawn**, **sdl3** — WebGPU device and window, only with the `webgpu` manifest feature (see "WebGPU renderer")
- **nlohmann_json** — JSON parsing & serialization
- **spdlog** — Logging
- **angelscript** — Scripting language

## Troubleshooting

### CMake can't find toolchain

Make sure `VCPKG_ROOT` is set:

```bash
echo $VCPKG_ROOT  # macOS/Linux
echo %VCPKG_ROOT%  # Windows
```

For WASM, also check `EMSDK`:

```bash
echo $EMSDK  # macOS/Linux
echo %EMSDK%  # Windows
```

### Build fails with missing dependencies

VCPKG downloads and builds dependencies on first configure. If a build stalls or fails:

1. Delete `build/` and try again
2. Check that `VCPKG_ROOT` points to the right directory
3. For WASM, ensure `EMSDK` is active: `source $EMSDK/emsdk_env.sh` (or `. %EMSDK%/emsdk_env.ps1` on Windows)

### Emrun won't start

- Make sure EMSDK is in your PATH: `which emrun` (macOS/Linux) or `where emrun` (Windows)
- Use the full path if needed: `/path/to/emsdk/upstream/emscripten/emrun`

---

**Last updated**: December 2026 **Framework version**: 0.16.0
