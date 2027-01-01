# Game Engine — Framework Documentation

The engine is a small, data-driven C++23 game engine built on **Flecs 4.x** (ECS), **WebGPU** (rendering,
through Dawn), **SDL3** (window and input), **miniaudio** (audio), **Jolt** (physics), **AngelScript** (scripting) and **nlohmann_json**
(data). Everything is a module that a single `EngineContext` imports into one Flecs world; game behavior is expressed
as **components + systems + data**, not hardcoded branches.

This folder is the framework-level reference. It consolidates and cross-links the per-module
`README.md` files (which remain the authoritative deep-dive for each subsystem).

## Start here

| Doc                                                | What it covers                                                                                                                                                 |
|----------------------------------------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [GLOSSARY.md](GLOSSARY.md)                         | Canonical vocabulary: engine-domain terms and any term where this codebase's meaning diverges from general ECS/Flecs usage.                                    |
| [adr/](adr/)                                       | Architectural Decision Records: the non-obvious, hard-to-reverse decisions recorded with their rationale.                                                      |
| [architecture.md](architecture.md)                 | The big picture: `EngineContext`, module import order, the frame loop, the pipeline **phases**, and the **pause** model.                                       |
| [ecs-components.md](ecs-components.md)             | Core ECS conventions, the shared `Transform`/`WorldTransform`, singletons (`RngState`, refs), tags (`Pausable`, scene tags), and per-module component catalog. |
| [scenes.md](scenes.md)                             | The `Scene` interface and its **lifecycle methods**, scene registration/activation/reload, per-scene pipelines, and the queued-write hazard.                 |
| [systems-reference.md](systems-reference.md)       | Every registered **system** and **observer**, its phase, scene scope, and pausability — one table per module.                                                  |
| [scripting-api.md](scripting-api.md)               | The backend-agnostic **scripting API**: component accessors, singletons, globals, key codes, and the script lifecycle.                                         |
| [script-api-reference.md](script-api-reference.md) | **Complete catalogue** of every type, global, component method, and constant exposed to scripts, grouped by module.                                            |
| [ui.md](ui.md)                                     | The data-driven **UI components**, factories, layout/interaction/render systems, and scripting/tooling hooks.                                                  |
| [upgrade-guide.md](upgrade-guide.md)               | What a game changes to move to each Framework release: every breaking change, old form to new, from 1.0 on.                                                    |
| [render-migration.md](render-migration.md)         | Every game-facing API change of render phases 1 to 4, old form to new, for a game out of the build. Deleted once phase 4 is done.                              |

## Directory structure

```
src/engine/
├── engine_context.{hpp,cpp}  # Owns the world and imports all modules (dependency injection)
├── app/                      # Frame loop: the window's poll and present, fixed_step::RunFrame() step
├── engine.hpp                # Public header: #include "engine/engine.hpp" for all modules
│
├── core/                     # Shared utilities (math, hashing, etc.)
├── ecs/                      # ECS metadata (components, phases, pausable and fixed-step tags, pipeline builders)
├── window/                   # The Window: input, frame pacing and the Canvas (window/sdl/)
├── gfx/                      # WebGPU: GPU start-up and window surface (not a Flecs module)
│
└── <moduleA>/, <moduleB>/, …  # Flecs modules (each imports via world.import<T>())
    ├── <module>_module.{hpp,cpp}   # Module entry point; registers systems & observers
    ├── <module>_components.hpp     # Plain-data component structs
    ├── <module>_*.hpp/cpp          # Helper files (systems, callbacks, loaders)
    └── README.md                   # Deep-dive for the module
```

Each **Flecs module** lives under `src/engine/<name>/` and registers itself into the world via `world.import<T>()`. The
`EngineContext` (`src/engine/engine_context.cpp`) imports all modules in dependency order. The **frame loop**
(`src/engine/app/`) owns `EngineContext`, calls `fixed_step::RunFrame(world, dt)` each Frame, and drains the deferred
task queue.

| Module        | Kind         | Registers                                                                                              | README                                                                                                        |
|---------------|--------------|--------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------|
| `ai`          | simulation   | general-purpose AI subsystems (behaviour trees, etc.)                                                  | [ai](../src/engine/ai/README.md)                                                                              |
| `assets`      | data/service | Asset entities (ADR 0012): `Load*` by path, Asset Role pairs, runtime images and meshes                | [assets](../src/engine/assets/README.md)                                                                      |
| `audio`       | simulation   | `SoundEffect`/`Music`, `UseSound`/`UseMusic` Asset Roles, playback systems                             | [audio](../src/engine/audio/README.md)                                                                        |
| `core`        | foundation   | foundational math and value types used throughout the engine                                           | [core](../src/engine/core/README.md)                                                                          |
| `debug`       | tooling      | the debug UI behind `IDebugUiBackend`; `ecs::OnDebugUI` phase | [debug](../src/engine/debug/README.md) |
| `dev_panels`  | tooling      | the Engine, System Stats and GPU Timings panels | [dev_panels](../src/engine/dev_panels/README.md) |
| `draw2d`      | foundation   | nothing: `DrawList`, the Frame's one 2D list as plain data | [draw2d](../src/engine/draw2d/README.md) |
| `fixed_step`  | management   | `FixedStepConfig`/`FixedStepState` singletons; `RunFrame`/`RunTick`; fixed-step and sample pipelines | [fixed_step](../src/engine/fixed_step/README.md) |
| `graph`       | data/service | directed-graph and rooted-tree data structures (C++ value types + ECS entity components)               | [graph](../src/engine/graph/README.md)                                                                        |
| `input`       | simulation   | `InputState` singleton, poll + reset systems                                                           | [input](../src/engine/input/README.md)                                                                        |
| `level`       | data/service | `LevelRegistry` singleton; JSON → entity tree loaders                                                  | [level](../src/engine/level/README.md)                                                                        |
| `networking`  | management   | `NetworkStatus` singleton; makes the world a private Server (experimental, optional)                   | [networking](../src/engine/networking/README.md)                                                              |
| `noise`       | data/service | `NoiseRegistry`/`NoiseConfig` singletons; Perlin, Simplex, Value, Worley generators; scripting globals | [noise](../src/engine/noise/README.md)                                                                        |
| `particles`   | simulation   | `ParticleEmitter`/`Particle`, emit + update systems                                                    | [particles](../src/engine/particles/README.md)                                                                |
| `pathfinding` | simulation   | navigation graph abstraction + pluggable pathfinding algorithms                                        | [pathfinding](../src/engine/pathfinding/README.md)                                                            |
| `physics`     | simulation   | Jolt bodies, step/sync systems, collision events                                                       | [physics](../src/engine/physics/README.md)                                                                    |
| `profiling`   | tooling      | backend-agnostic instrumentation (plots, zones, frame marks); Tracy backend                            | [profiling](../src/engine/profiling/README.md)                                                                |
| `save`        | data/service | `SaveRegistry` singleton; schema-driven JSON save/load                                                 | [save](../src/engine/save/README.md)                                                                          |
| `settings`    | data/service | reflected singletons registered as sections of a save slot (`AudioSettings` built in); settings modal  | [settings](../src/engine/settings/README.md)                                                                  |
| `scene`       | management   | scene lifecycle observers + tick/input/UI systems                                                      | [audio](../src/engine/audio/README.md)                                                                         |
| `scripting`   | runtime      | backend singleton, script lifecycle observers + tick systems                                           | [scripting](../src/engine/scripting/README.md) · [angelscript](../src/engine/scripting/angelscript/README.md) |
| `spatial`     | simulation   | `Transform`/`WorldTransform`, transform propagation system                                             | [spatial](../src/engine/spatial/README.md)                                                                    |
| `tilemap`     | simulation   | `TileMap`/`Tile`, tilemap update system                                                                | [tilemap](../src/engine/tilemap/README.md)                                                                    |
| `timer`       | simulation   | `Timer`/`Cooldown`/`Tween`, three advance systems                                                      | [timer](../src/engine/timer/README.md)                                                                        |
| `window`      | runtime      | `FrameClock`/`Canvas`/`WindowSettings` singletons, window events, the event poll      | [window](../src/engine/window/README.md) |
| `render`      | simulation   | primitives, lights, camera, draw systems, resolve observers                                            | [render](../src/engine/render/README.md)                                                                      |
| `ui`          | simulation   | UI components, layout/interaction/render systems                                                       | [ui](../src/engine/ui/README.md)                                                                              |

## Conventions in one screen

- **Data-driven** — new content = a JSON entry / data-table row, not a new `if`/`else`.
- **Components are plain data** — no logic, no virtual methods; tags are zero-size structs.
- **Systems are stateless** — query components, use `it.delta_time()` for timing.
- **Singletons** via `world.get<T>()` / `world.get_mut<T>()` for global state.
- **Phase vs. scene filter are separate** — order with a single `.kind(phase)`, then a mode tag
  (`.add<ecs::GameScene>()` / `.add<ecs::MenuScene>()`) for pipeline filtering, or `.child_of(sceneRoot)` from a
  scene's `Load()` for one scene only. Untagged systems run in **every** scene.
- **Pausing is data** — add `.add<engine::ecs::Pausable>()` to a system to make it stop while the game is paused; omit
  it to keep running (input, rendering, audio, UI).
- **Entity linkage** — use relationships (e.g., `RenderWith`, `LookAt`) in JSON with `"link"` and `"refs"` fields to
  declare parent-child and cross-entity relationships; the level loader resolves them after building the tree.
- **Library seams** — game/engine logic uses data and module functions (`window::Canvas`, `save::Write`), never SDL,
  WebGPU or miniaudio directly; each library sits behind its module's adapter (ADR 0001).
- **Game code includes** — import `#include "engine/engine.hpp"` to access all engine modules, components, and
  singletons. The one-way dependency (engine never includes game code) is maintained, making this safe and convenient.
- **Naming** — `snake_case` files, `PascalCase` types/methods/functions, `camelCase` locals/fields.

See [CODING_STANDARDS.md](../CODING_STANDARDS.md) for the coding rules and [AGENTS.md](../AGENTS.md) for build commands.
