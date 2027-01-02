# Architecture

## The `EngineContext`

`engine::EngineContext` (`src/engine/engine_context.{hpp,cpp}`) owns what every subsystem needs and wires it
together in a fixed order:

- the `window::IWindow` (`SdlWindow` on desktop and the web, the null one headless), which outlives the rest,
- the `render::IRenderer`,
- the single `flecs::world`, whose singletons own the audio, debug UI and save backends,
- a `DeferredTaskQueue` for work that must run *outside* the ECS progress step.

It publishes non-owning handles as Flecs singletons so world-only code can reach them without a global:

```cpp
world.set<window::WindowRef>({window.get()});          // engine code only; games read Canvas, FrameClock, ...
world.set<EngineContextRef>({this});                  // context->... from a world-only module ctor
world.set<ecs::RngState>({});                          // deterministic RNG (splitmix64)
```

### Module import order (this order matters)

The constructor imports modules in dependency order. Core is imported first: it reflects the
types every other module's components use (`vec2`, `vec3`, `Rgba`) and depends on no module. Level and scripting follow,
before the rest, which register their level loaders and script bindings from inside their constructors (ADR 0003).
Scripting exposes core's types itself. Reflection happens at construction time (not inside an observer) so the
structural changes are not deferred.

For the complete module order, see `src/engine/engine_context.cpp`.

`InitializeRemoteAPI(world)` is called last on desktop (the Flecs REST API needs TCP sockets, which browsers lack,
so it is compiled out under `__EMSCRIPTEN__`). A build configured with `-DENABLE_REST_API=OFF` defines `ENGINE_NO_REST_API`,
which makes the call a no-op; CI's game artifacts build that way.

The **game** layer is a separate Flecs module (`game::GameModule`, `games/sandbox/src/game/game.cpp`) imported on top of the engine.
It reads `EngineContextRef`, registers the save schema, registers scenes, and activates the title scene.

## The two libraries

The engine builds as `engine_lib`, which is headless, and `engine_presentation` on top of it: `RunApp`, `gfx` less
`gfx/shaders`, the WebGPU Renderer, the SDL Window, the ImGui debug UI and the miniaudio backend (ADR 0015). The root
`CMakeLists.txt` lists the presentation sources; every other file under `src/engine/` is `engine_lib`'s, which reaches a
window, renderer or sound device only through the seams of ADR 0001. A headless program (a Server) starts with
`engine::RunHeadless` and is built with `setup_server_target` (`src/engine/app/README.md`).

## Folder layers

Each folder of `src/engine/` includes only folders in the layers below it:

| Layer | Folders |
|---|---|
| Shell | `app`, and `engine_context.*` and `engine.hpp` beside the folders |
| Features | `ai`, `dev_panels`, `dialog`, `networking`, `particles`, `pathfinding`, `physics`, `settings`, `tilemap`, `ui` |
| Rendering | `render` |
| Services | `animation`, `assets`, `audio`, `debug`, `fixed_step`, `font`, `graph`, `input`, `noise`, `profiling`, `save`, `scene`, `spatial`, `timer`, `window` |
| Foundation | `ecs`, `core`, `draw2d`, `gfx`, `level`, `scripting` |

Folders of one layer may include each other, but never in a loop: `tests/unit/engine_folders_test.cpp` fails on one and
names the includes that close it. When two folders need the same type, move the type into the lower one.

A folder's index header, `<folder>/<folder>.hpp`, is its public side. A game includes those, `engine.hpp` and
`engine_context.hpp`, plus `app/run_app.hpp`, `app/run_headless.hpp`, `app/flecs_remote.hpp` and
`physics/jolt/jolt_module.hpp` where it needs them. The same test checks every game's `src/`; a game's tests may include any header.

## The frame loop

`engine::App` (`src/engine/app/app.cpp`) is intentionally tiny — the whole Frame is one `fixed_step::RunFrame`
bracketed by the window's poll and present:

```cpp
void App::Tick() const {
    PollFrame();                         // window::PollWindow: settings, FrameClock, InputSample, window events
    RunFrame();                          // the rest, below; a Game with work of its own between them calls the two itself
}
void App::RunFrame() const {
    debug_ui.BeginFrame(canvas_size, dt);
    fixed_step::RunFrame(world, dt); // sample input, run 0..N Ticks, then the Frame pipeline
    renderer->Render(world.get<render::RenderFrame>());
    window.Present();
}
void App::PostTick() const { context_->GetDeferredTaskQueue().ProcessTasks(); }
```

`RunFrame` runs a Frame in three steps ([fixed_step](../src/engine/fixed_step/README.md), ADR 0008):

1. the `ecs::FrameSample` systems (`InputPoll`, `ActionEvaluate`, `UIPointerSample`), once;
2. zero to `max_catch_up_ticks` **Ticks**, as the fixed step's accumulator decides: each runs the active scene's
   fixed-step pipeline (the `ecs::FixedStep` systems, such as the physics step) once with the fixed dt;
3. `world->progress(dt)`: whichever Frame **pipeline** is currently active (see [scenes.md](scenes.md) for how the
   active scene selects its pipeline).

The Frame rate (`WindowSettings::frame_rate`: a cap, vsync or uncapped) and the Tick rate (`FixedStepConfig::tick_rate`)
are separate levers. `PostTick()` drains the deferred task queue for actions that cannot safely run mid-progress.

## Pipeline phases

Systems are ordered by the Flecs built-in phases plus three engine-defined phases, `ecs::OnUI`, `ecs::OnUIFlush` and
`ecs::OnDebugUI`.
Within a phase, registration order and explicit dependencies decide ordering. A FixedStep system keeps its phase, which
orders it within the Tick's own pipeline; the table names the Tick's systems in their phase too.

| Phase                  | Purpose                        | Representative systems                                                                                                                     |
|------------------------|--------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------|
| `flecs::OnLoad`        | Sample inputs (before the Ticks) | `InputPoll`, `ActionEvaluate` (FrameSample)                                                                                               |
| `flecs::PreUpdate`     | Lay out UI                     | `UILayout`, `ScriptPreTick`                                                                                                                |
| `flecs::OnUpdate`      | Simulation + interaction/logic | physics step (on the Tick), `TimerAdvance`, `ParticleEmit/Update`, UI interaction, `SoundEffectPlayback`, `ActiveSceneTick/Input`, `ScriptOnTick` |
| `flecs::OnStore`       | Fill the RenderFrame           | `ClearRenderFrame` → `ExtractView` → `ExtractLights` → shapes and meshes → `ExtractAssets` → `ExtractLines` (incl. `PhysicsDebugRender`'s, queued in `PreStore`) |
| `flecs::PreStore`      | Build the UI's 2D commands     | `UIBuildDrawList`                                                                                                                          |
| `ecs::OnUI` *(custom)* | Push 2D overlays onto the 2D list | `ActiveSceneUI` (a scene's `DrawUI`), `PathDebugDrawSystem`, `ActiveSceneDebugUI`                                                       |
| `ecs::OnUIFlush` *(custom)* | Hand the 2D list to the frame | `UIExtractDrawList` moves it into `RenderFrame::canvas`, drawn on top of 3D                                                         |
| `ecs::OnDebugUI` *(custom)* | ImGui debug UI on top of all | `DebugUiFinish` sets `RenderFrame::debug_ui` (panels themselves run in `OnUpdate`, e.g. `EngineDebugPanel`)                        |
| `flecs::PostUpdate`    | Clear per-frame state          | `InputResetFrameState`, `ScriptPostTick`                                                                                                   |

`ecs::OnUI` and `ecs::OnUIFlush` are registered in the scene module as real Flecs phases, `OnUI` **depending on**
`flecs::OnStore` and `OnUIFlush` on `OnUI`, guaranteeing 2D composites on top of 3D and the 2D list is drawn after
every overlay has pushed onto it, regardless of module import order:

```cpp
world.component<ecs::OnUI>().add(flecs::Phase).add(flecs::DependsOn, flecs::OnStore);
world.component<ecs::OnUIFlush>().add(flecs::Phase).add(flecs::DependsOn, world.component<ecs::OnUI>());
```

All 2D drawing goes through one list, `draw2d::DrawList`: the UI tree, a scene's overlay and debug overlays push
commands at a layer, and `UIExtractDrawList` hands them to the frame in `(layer, seq)` order. See
[`src/engine/ui/README.md`](../src/engine/ui/README.md#the-2d-list).

The deliberate split of UI across phases — **layout** in `PreUpdate`, **interaction** in `OnUpdate`
(reading input sampled in `OnLoad`, before `PostUpdate` clears it), **render** in `OnUIFlush` — means UI behaves like
ordinary simulation with no one-frame input lag.

`ecs::OnDebugUI` (registered by `debug::DebugModule`) depends on `ecs::OnUIFlush`. The ImGui frame opens in
`App::Tick`, before any phase, so debug panels call widgets from `OnUpdate`, and `InputPoll` withholds
what `DebugUiReportCapture` says the debug UI captured. The module owns the debug UI, the null one until `RunApp` sets the ImGui adapter. See [`src/engine/debug/README.md`](../src/engine/debug/README.md).

See [systems-reference.md](systems-reference.md) for the full per-module system/observer table.

## Transform and WorldTransform

**Design principle**: author `Transform` (local position/rotation/scale), never `WorldTransform` (world space). The
engine computes and maintains `WorldTransform` exclusively.

- **`TransformSeedWorldTransform` observer** (`OnSet Transform`): every time `Transform` is set, this observer seeds
  `WorldTransform` from it, composed with the parent's current `WorldTransform`. This is the **only** place
  `WorldTransform` is hand-authored, and for rigid bodies (which `TransformPropagation` skips, by the `spatial::WorldTransformOwned` tag physics gives them) it is how a set
  `Transform` reaches the physics body.
- **`TransformPropagation` system** (`PreStore`): For parented and unparented entities carrying `Transform`, this system
  computes the parent's `WorldTransform` matrix (if parented) or uses `Transform` directly (if root), and applies it.
  This is the canonical writer for `WorldTransform` in simulation.
- **Physics backend**: For dynamic rigid bodies, Jolt owns `WorldTransform` after each physics step (via
  `PhysicsSyncFromBackend`).

Hand-writing `set<WorldTransform>()` after initialization is error-prone and will be overwritten by propagation/physics.
Keep `Transform` in sync with gameplay intent; the engine keeps `WorldTransform` consistent automatically.

## Entity linkage and relationships

The level loader supports first-class entity **relationships** in JSON:

- **`link`** — declares an implicit parent→child relationship. E.g., a material entity nested under a renderable
  declares `"link": "render_with"`, and the render module's `LinkLoader` wires `RenderWith(parent → material)`.
- **`refs`** — declares named-entity relationships. E.g., a camera declares `"refs": { "look_at": "Player" }`, and the
  render module's `RefLoader` wires `LookAt(camera → Player)` once all named entities are built.

Both are resolved by the level loader's `EntityBuilder`, which builds the tree first, then resolves links and refs in a
second pass. This decouples the definition order and allows cross-references (e.g., a camera can reference a player
entity defined anywhere in the level).

## File references in levels

The level loader supports `@file:path` references to compose entity definitions and component data across multiple
JSON files. This enables reusable entity templates, shared component data, and nested file structures at any nesting
level.

The `@file:` sigil can appear:

- **In entity/children arrays**: `"entities": [ "@file:entities/player.json", { ... } ]`
- **In component values**: `"tileset": "@file:components/tileset_data.json"`

When a file is loaded, its path is resolved **relative to the referencing file's directory**. This makes entity files
self-contained and portable: an entity file in `entities/player.json` can load its own children from
`children/player_material.json` without caring where the root level file lives.

### Example

**`tilemap_map.level.json`** (root level):

```json
{
  "entities": [
    {
      "name": "BasicRegistry",
      "components": {
        "tileset": "@file:components/basic_tileset.json"
      }
    },
    "@file:entities/bt_wanderer_npc.json"
  ]
}
```

**`components/basic_tileset.json`**:

```json
{
  "path": "data/tilesets/basic.json"
}
```

**`entities/bt_wanderer_npc.json`** (defines an entity; its paths resolve from `entities/`):

```json
{
  "name": "BtWandererNPC",
  "components": {...},
  "children": [
    "@file:../children/npc_material_blue.json"
  ]
}
```

**`children/npc_material_blue.json`**:

```json
{
  "link": "render_with",
  "components": {
    "material": {
      "color": [60, 100, 220, 255],
      "cast_shadow": false
    }
  }
}
```

Bare strings in entity/children arrays (without the `@file:` sigil) are reserved for future entity-by-name references
and are not treated as file paths.

The sigil, the path rule and a general resolver for other JSON (saves, configs) live in `engine::core`
(`src/engine/core/README.md`, "File References"); the level loader is built on the same primitives.

## The pause model

Pausing is **data**, not a branch in every system. A system that advances the simulation carries the zero-size tag
`engine::ecs::Pausable` (`src/engine/ecs/pausable.hpp`). A scene built with `.pausable = true` gets a second
"paused" pipeline that filters those systems out (`SceneBase::BuildPipelines`, also the default):

```cpp
BuildPipelines(world, {.excluded_tag = world.id<ecs::MenuScene>(), .pausable = true});
```

Pause also stops the whole fixed step: while `ecs::Paused` is on the world no Tick runs, so FixedStep systems need no
`Pausable`.

Toggling pause is a world tag:

```cpp
world.add<engine::ecs::Paused>();     // switch active scene to its paused pipeline
world.remove<engine::ecs::Paused>();  // restore the running pipeline
```

The scene-management module observes `Paused` (`OnAdd`/`OnRemove`) and calls
`world.set_pipeline(scene->GetPausedPipeline() | GetPipeline())` for the active scene. Systems that must keep running
while paused — input polling, rendering, audio, and menu/UI logic — simply **omit**
the `Pausable` tag.

**Which systems pause** (carry `Pausable`): physics, particles, timers, and script ticks. **Which keep running** (no
`Pausable`): input, render, UI, scene tick/input/UI, audio playback.

## Determinism

`ecs::RngState` is a splitmix64 generator seeded to a constant, exposed as a world singleton so runs are reproducible
from a seed. Systems that need randomness (e.g. particle emission) pull from
`world.get_mut<ecs::RngState>()` rather than `rand()`.

## Related

- Bootstrapping & DI: `src/engine/engine_context.{hpp,cpp}`
- Frame loop: `src/engine/app/app.cpp`, `src/engine/app/run_app.cpp`,
  `src/engine/app/run_headless.cpp`
- Tuning constants: `constants.hpp` (all `constexpr`, per the data-driven convention)
