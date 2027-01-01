# Coding Standards

The rules code in this repo follows. Read it before writing code and apply every rule when reviewing a diff. Each rule is
citable by its heading. Flecs API details and crash gotchas live in the `flecs-systems` skill; load it before touching
Flecs code. Decisions with history behind them are in `docs/adr/`.

## Data-driven design

- **Behaviour lives in data.** Fields, buffs, chapters, Shifts and kinds are JSON entries parsed at load time. A new
  variant is a JSON entry and zero (or minimal) C++. An `if (type == "foo") … else if (type == "bar")` chain means the
  difference belongs in data or a handler registry.
- **Open-ended taxonomies are string-keyed registries.** Procedural-generation types (biomes, terrain features, history
  events), Station/prop/Item kinds and the like get a string-keyed registry with per-entry data, so a designer adds one
  without a rebuild. A closed `enum class` fits only a set fixed by the code or an external specification (a wire
  protocol, the Actions the game's own code reads). Ask of every enum: could a designer add a variant without C++?
- **Enums cross data boundaries as strings.** Loaders read the enum's name (`"projection": "orthographic"`); a reflected
  enum registers its names with `.constant()` so the Explorer and REST API show them, and keeps the default `int`
  underlying type.
- **Tuning constants are `constexpr` in a shared header** (`constants.hpp`, a game's `*_constants.hpp`) or in a data
  file when designers tune them. Implementation constants that only one algorithm uses (iteration counts, epsilons)
  sit at the top of that `.cpp`'s anonymous namespace. Repeating a magic number across files means it wants a header.
- **Game-specific assets live in the game's own `games/<name>/assets/`.** Its JSON, textures, audio, fonts, scripts and
  levels go there, never in the root `assets/`, which holds only content more than one Game Target uses. The build
  layers both under one runtime asset directory, so code and data refer to a file by the same path wherever it sits
  on disk (e.g. `audio/crabnado/split.wav`). Tests and asset-generating tools point at the game's folder too.
- **JSON goes through the shared helpers.** Engine code uses `engine::core` (`LoadJsonFile`, the `J*` field parsers);
  a game routes every JSON load through one reader of its own. Load errors name the file and the bad entry.

## Simplicity and patterns

- **Simplicity is the default.** Add a pattern, abstraction layer or extension point only when it measurably pays: it
  removes code, or improves developer or authoring UX by tens of percent. Weigh it: how many variants realistically
  exist, does it shrink the total code, is the result considerably easier to work with?
- **Patterns earn their place at the third variant.** A flat `if` covers 2–3 stable cases. Reach for Strategy /
  Handler (new variant = handler + registry entry), Registry / Pool (central ownership, string-id lookup) or Factory
  (building levels from data) when a third instance appears or third-party extension is the point.
- **Abstractions have a second user.** A hook, parameter or base class with one user is premature: inline it.
- **Duplication of intention gets unified.** Two pieces of code solving the same problem (the same integration loop,
  the same query, the same algorithm) share one function, component, handler registry or data field.
- **Bespoke special cases get generalized.** Hard-coded entity or type names, asset paths, or one feature
  special-cased where the behaviour applies broadly move to data, a registry, shared components or a factory.
- **One convention per concern.** Error handling, events vs callbacks and similar choices stay consistent within a
  subsystem; a system doing many jobs is split into focused systems.

## ECS (Flecs 4.x)

### Components, tags, singletons

- **Components are plain-data structs**: no virtual methods, no logic. A method earns its place only by doing real
  work on a non-trivial member (a container), by computing a predicate, or as a factory (`WorldTransform::ComputeMatrix`,
  `Cooldown::Ready`). Prefer composition (add/remove components) over inheritance.
- **Tags are zero-size structs** used only for filtering, never for carrying data.
- **Singletons hold global state** via `world.set<T>({})` / `world.get<T>()` / `world.get_mut<T>()`, kept as
  aggregates so `set<T>({})` works. No ad-hoc mutable globals.
- **Randomness is deterministic**: draw from `world.get_mut<ecs::RngState>()`, never `rand()` or a private generator.

### Registration and reflection

- **Every component is registered before use** with `world.component<T>()` in the module constructor (or before
  anything can reach it), tags, singletons and event-only types included. The build defines
  `FLECS_CPP_NO_AUTO_REGISTRATION`, so an unregistered type panics at first use (`set`, `add`, `has`, `try_get`,
  queries) with "component 'T' must be registered before use". Test builds keep the assert in Release too
  (`FLECS_KEEP_ASSERT`); shipping builds compile it out, so a missed registration there is undefined behavior.
  Code that must tolerate a world without some module asks `ecs::HasSingleton<T>` / `ecs::IsRegistered<T>`
  (`engine/ecs/registration.hpp`), never a bare `has<T>()`.
- **Reflect, then expose to scripts**: `.member<…>()` for the Explorer, then `RegisterComponentForScripts`. Use
  sequential `.member<T>("name")` when every field from first to last is listed in order; use pointer-to-member
  `.member(&T::field, "name")` as soon as any field in between is skipped.
- **A reflected enum on a scriptable component gets `<Enum>_*` script constants.** Scripts bind an enum member as an
  `int`, so register its values with `RegisterGlobalConstantsForScripts` (`Easing_*`, `BTStatus_*`, `Shape_*`) and list
  them in `docs/script-api-reference.md`; a script never writes a bare number.
- **A gameplay-facing engine API ships with its script binding** in the same change: a function or query a game calls
  (a physics raycast, a spawn helper) gets its AngelScript binding, a headless script test, and an entry in
  `docs/script-api-reference.md`. Scripts are first-class gameplay code, so they reach the same API C++ does.
- **Components the Explorer should show are reflected**, including the gameplay state a developer will inspect
  (positions, velocities, timers, relationships).

### Systems

- **Systems are stateless** and time themselves with `it.delta_time()`, never wall-clock time.
- **`.each()` for per-entity work, `.run()` for global or singleton work.** Names are unique `PascalCase`, registered in
  a `Register*System()` function or the module constructor.
- **One `.kind(phase)` per system.** A second `.kind()` silently replaces the first. Phases: `PreUpdate` input,
  `OnUpdate` logic/physics/AI/debug panels, `OnStore` 3D render, `OnUI` 2D overlays, `PostUpdate` per-frame cleanup.
- **Scene systems are scene-scoped**, in one of two ways: `.child_of(sceneRoot)` for a system that a scene's `Load()`
  creates under the root entity `Unload()` destroys (it runs in that scene only), or a mode tag
  (`.add<ecs::GameScene>()` / `.add<ecs::MenuScene>()`) for a system registered once in a module constructor (it
  runs in every gameplay or every menu scene, since scene pipelines filter on these). A scene's identity tag
  (`ArenaSceneTag`) belongs on the scene entity only: no pipeline filters on it, and `FindScene` ignores a system
  that carries it. An unscoped system runs in every scene.
- **Pausing is data** (ADR 0004): per-Frame simulation systems add `.add<ecs::Pausable>()`; input, render, UI, audio
  and debug systems omit it, and so do FixedStep systems (below), which pause stops with the whole fixed step.
- **Simulation that needs a fixed dt runs on the Tick** (ADR 0008): it adds `.add<ecs::FixedStep>()` (and no
  `Pausable`: pause stops the whole fixed step), never Flecs `interval` or an accumulator of its own. Presentation
  (animation, particles, camera, rendering) stays per Frame. A scene builds its pipelines with `ecs::FramePipeline` and
  `ecs::FixedStepPipeline`, and code that drives a world calls `fixed_step::RunFrame`, since `progress()` alone runs
  no Tick.
- **Event-driven over polling.** A discrete state change reacts through an observer (`OnSet` for values, `OnAdd` /
  `OnRemove` for structure) or an event; per-frame systems are for continuous work (movement, projectiles, rendering).
- **An observer that reads component data reacts to `OnSet`, never `OnAdd`** (ADR 0007). On the real world,
  `set<T>(v)` fires `OnAdd` with `T` default-constructed, before `v` is copied in. It must also tolerate any component
  order: level JSON applies components alphabetically, so a sibling component it reads may not exist yet.
- **Per-frame systems stay cheap**: no needless allocation, no redundant queries, no `O(n²)` scans in the hot path.
- **`modified<T>()` on an engine component fires its module's `OnSet` observer**, which may rebuild meshes or reset
  streaming state. Mutate engine data in place without `modified<>()` unless the rebuild is the point.
- **Change the world through the one the callback is handed** (`it.stage()`, `widget.world()`, a hook's or thunk's world
  argument). A world or entity kept from setup, and an entity from a captured query, belong to the real world, which
  Flecs makes read-only while systems run. Re-home a kept entity first: `stage.entity(kept).destruct()`.
- **`it.stage()` queues; `it.world()` is the real world.** Systems and observers read and change the world through
  `it.stage()`, whose changes apply at the next merge. `it.world()` is for what a stage can't do, and only where the
  real world is writable (an `OnAdd`/`OnSet`/`OnRemove` observer, an `.immediate()` system): creating a system,
  observer or pipeline, `set_pipeline`, a change the same code reads back, and raw C APIs that read world storage
  (`ecs_get_entities`, ...; reads work in any system).
- **A system raises an event with `.enqueue()`**, not `.emit()`, when any observer of it adds, removes, sets or
  destroys. `emit()` runs the observers and applies what they queued on the spot, while the real world is read-only.
- **Don't keep a stage past the callback.** A stage always queues, even outside `progress()`. Work put off to the
  `DeferredTaskQueue` takes the real world from the `EngineContext` (`*context->GetWorld()`), not a copy of
  `widget.world()`.

### Scenes

- **`Load()` registers before it spawns.** Registries, system registration and component registration come before the
  setup calls whose `OnSet` observers read them (`LoadObjectKindRegistry` before `SetupTilemap`). Spawn order is free
  once the module constructor has pre-registered every component.
- **`Load()` gets the real world** (ADR 0007), so its changes apply at once and it can look up and `get_mut<>()` what it
  just created. `Tick()` and `Unload()` get the stage, where a change isn't readable until the merge: guard a per-frame
  `get_mut<>()` in `Tick()` with `has<>()`.
- **`Unload()` undoes `Load()`.** Destroy the scene's root entities; hold no `flecs::entity` handles across an
  Unload/Load cycle. A scene can activate more than once.
- **Scenes are switched by identity** (`SceneId`, name), never a runtime entity id.

### Transforms and relationships

- **Author `Transform`, never `WorldTransform`** (ADR 0005). `TransformPropagation` or the physics backend computes
  `WorldTransform`. Each `set<Transform>` seeds it from the parent's current `WorldTransform`, so during a scene `Load()`
  it is only as fresh as the parent was when the child's `Transform` was set; load-time code reads `Transform`.
  Setting a rigid body's `Transform` teleports its body.
- **Relationships, not stored copies.** Link entities with first-class relationships (`RenderWith`, `LookAt`) and
  derive dependent values each frame from the target: a camera with a target is authored as
  `"refs": {"look_at": "PlayerEntity"}`, and its aim comes from the target's `WorldTransform`, not a stored position.
- **Level JSON declares links with `"link"`** (parent→child) **and `"refs"`** (named cross-references), resolved in a
  second pass; a module registers their loaders with `RegisterLink` / `RegisterRef` in its constructor.

## Platform and dependencies

- **Every SDL, WebGPU, miniaudio and ImGui call lives behind a seam** (ADR 0001): the window behind
  `window::IWindow` (games read `window::Canvas`, `FrameClock` and `core::AssetRoot` and write `WindowSettings`), audio
  behind `audio::IAudioBackend` (games call `audio::PlaySound` and friends), the debug UI behind
  `debug::IDebugUiBackend` (panels draw with `debug::GetDebugUi(world)`),
  saves behind `save::ISaveBackend` (games call `save::Write` and friends), drawing behind
  `render::IRenderer` (ADR 0010; `WebGpuRenderer` in `engine/render/webgpu/`). Game and engine logic use their interfaces
  and POD types (`Rect`, `Rgba`, glm).
- **Game logic reads input through the engine**: named Actions from the Game's Action Map
  (`input::GetAction`, `ActionPressed`; input README), never keys, buttons or mouse movement. `InputState` is the last
  resort, for what an Action can't say, such as the pointer's position. `GameInput.GamesReadActions` checks it.
- **Includes point one way**: engine code never includes game code; game code includes `engine/engine.hpp`.
- **An engine folder includes only the folders below it** (`docs/architecture.md`, "Folder layers"). A loop fails
  `EngineFolders.NoneDependsOnItselfThroughOthers`; move the shared type into the lower folder.
- **A game includes only public headers**: `engine/engine.hpp`, `engine/engine_context.hpp`, a folder's index header
  `engine/<folder>/<folder>.hpp`, and the few `PublicHeaders.GamesIncludeNothingElse` names. Everything else is the
  engine's to move. To give games a type, export it from the index header.
- **Engine code includes a module through its index header**, `engine/<module>/<module>.hpp`
  (`engine/graph/graph.hpp`), never `engine/engine.hpp`, and only the modules it uses. A header includes what it
  names, so it compiles on its own: one that relies on an earlier include of another module breaks the first time it
  is included first. Files inside a module include their siblings directly (`"dialog_components.hpp"`).

## Logging

- **Code holding a world logs through `ecs::Log(world)`** (`it.stage()` in a system), not `spdlog::info` and
  friends, so with two worlds in one process each line says which world wrote it (the World Logger, see
  `src/engine/ecs/README.md`). Only code with no world in reach (`main`, a free helper taking none) calls `spdlog::*`
  directly; don't add a `flecs::world` parameter just to log. Older Framework code still calls `spdlog::*`: convert a
  call when you touch it.

## Code style

Formatting (tabs, braces, line length) is `.clang-format` and `.editorconfig`; run the formatter rather than reviewing
it by eye. The "Verify before calling work done" list in `AGENTS.md` has the changed-lines check and its fix.

- **C++23 is welcome**: `std::expected`, `std::erase_if`, ranges, structured bindings, designated initializers.
- **Names**: `snake_case` files, `PascalCase` types/functions/methods, `camelCase` locals and fields; constants
  follow the surrounding file. Identifiers use the glossary's words (`docs/GLOSSARY.md`, and a game's own `GLOSSARY.md`), never the
  synonyms it lists under _Avoid_.
- **Module and interface names**: a folder's Flecs module is `<Folder>Module` in `<folder>_module.hpp`, and a header of
  its components is `<folder>_components.hpp`. An interface the engine calls through takes an `I` (`IRenderer`); a base class a
  game extends ends in `Base` (`SceneBase`). In prose the glossary word stands: "the Renderer", "the Window".
- **One concern per file.** A file edited for two unrelated reasons wants splitting.
- **Shallow nesting**: early returns over deep `if`/`else` trees.
- **Single-line bodies only for** a control statement, a return, an increment/decrement or a simple assignment;
  everything else gets braces and newlines.
- **Comments say why and state contracts**: a public function or struct documents what it promises and its
  preconditions; a non-obvious algorithm is explained.

## Docs stay in sync

- **A change updates the docs it touches in the same commit**: the module's `README.md`, `docs/*.md`, JSON schema
  notes, and comments describing old behaviour. A stale doc is a defect, not a nitpick.
- **New terms go in the glossary** rather than new synonyms.

## Tests

- **Tests check behaviour a player, designer or caller would notice**, through a public seam (a harness, a module's
  API), with behaviour-named `TEST`s. Expected values come from the spec or a worked example, never recomputed the
  way the code computes them.
- **A new authored engine component appears in the scene-equivalence test** (`tests/scene_equivalence/`, see the
  `create-module` skill) and `COMPONENT_COVERAGE.md`. Authored means level JSON can set it. A runtime-only singleton
  or component (`RngState`) needs neither.
- **Engine tests register with `add_engine_test`**, a Game Target's with its own helper (`add_<game>_test`), so
  `ctest --preset desktop-test-release` runs them all. The game's helper adds each test to a `<game>_tests` target
  and labels it `<game>` (`games/crabnado/tests/CMakeLists.txt`): CI's Build Games workflow builds and runs only
  that, and the engine workflow only `engine_tests` / label `engine`.
