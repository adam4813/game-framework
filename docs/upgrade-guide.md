# Upgrade guide

What a game changes to move to each Framework release, newest first. It lists every change that stops a game from
compiling, loading or behaving as before. `CHANGELOG.md` has the features and the reasons. For changes before 1.0, see
the "Breaking changes" of each `CHANGELOG.md` entry and [render-migration.md](render-migration.md).

The Framework keeps no aliases or forwarding headers for a renamed API, so the compiler finds most of what this page
lists. **It can't find full Flecs paths, level JSON and scripts**: search a game's tools, saved queries and assets for
those.

## Adding an entry

A PR that breaks a game-facing API adds its entries here, under the next release, in the same PR.

- A rename or move that swaps one for one is a row in that release's table. Give the include when it changes.
- Anything else gets a heading of its own under "Behavior", with what the game does about it.
- Give each old name exactly as games write it, so a search for it lands here.

## 1.0 (unreleased)

The Framework's modules are being reordered so that each depends only on those below it. Types move to the module at
the bottom of everything that uses them.

### Renamed and moved (C++)

| Old | New | Include |
|-----|-----|---------|
| `window::AssetRoot` | `core::AssetRoot` | `engine/core/core.hpp` |
| `assets::ResolveAsset(world, path)` | nothing, or `core::ResolvePath(world.get<core::AssetRoot>(), path)`: see [Behavior](#behavior) | `engine/core/core.hpp` |
| `window::Window`, `render::Renderer` | `window::IWindow`, `render::IRenderer` | |
| `audio::SynthSource` | `audio::ISynthSource` | |
| `scripting::ScriptCallContext`, `scripting::ScriptFunctionHandle` | `scripting::IScriptCallContext`, `scripting::IScriptFunctionHandle` | |
| `assets::AssetModule` | `assets::AssetsModule` | |
| `debug::DebugUiModule` | `debug::DebugModule` | `engine/debug/debug_module.hpp` (was `debug_ui_module.hpp`) |
| `profiling::ProfilerModule` | `profiling::ProfilingModule` | |
| `scene::SceneManagementModule` | `scene::SceneModule` | |
| `WorkleyGenerator` | `WorleyGenerator` | |
| | | `engine/scene/scene_base.hpp` (was `scene-base.hpp`) |
| | | `engine/particles/particles_components.hpp` (was `particle_components.hpp`) |
| `engine::DeferredTaskQueue` | `core::DeferredTaskQueue` | `engine/core/core.hpp` (was `engine/app/deferred_task_queue.hpp`) |
| `ai::Blackboard` | `core::Blackboard` | `engine/core/core.hpp` (was `engine/ai/ai_components.hpp`) |
| `ui::UIDrawList`, `ui::UIDrawCommand`, `ui::UIDrawKind` | `draw2d::DrawList`, `draw2d::DrawCommand`, `draw2d::DrawKind` | `engine/draw2d/draw2d.hpp` |
| `ui::kSceneOverlayLayer`, `ui::kDebugOverlayLayer` | the same names in `draw2d::` | `engine/draw2d/draw2d.hpp` |
| `render::Material`, `render::Translucent` | the same names in `assets::` | `engine/assets/material.hpp` |
| `render::Albedo`, `render::NormalMap`, `render::OrmMap`, `render::EmissiveMap` | the same names in `assets::` | `engine/assets/material.hpp` |
| `render::UseShader`, `render::SurfaceInputs`, `render::SurfaceParam` | the same names in `assets::` | `engine/assets/material.hpp` |
| `scene::GameScene`, `scene::MenuScene`, `scene::Paused` | the same names in `ecs::` | `engine/ecs/ecs.hpp` |
| `physics::jolt::JoltModule` | the same name | `engine/physics/jolt/jolt_module.hpp` (`engine.hpp` and `physics.hpp` no longer include it) |
| `physics::RestoreCharacter`, `physics::StepCharacterTick` | the same names | `engine/physics/character_replay.hpp` (was `engine/physics/jolt/character_step.hpp`) |
| `debug::GpuTimingsHistory`, `debug::RegisterGpuTimingsPanel`, `debug::RegisterSystemStatsPanel` | the same names in `dev_panels::` | `engine/dev_panels/` (was `engine/debug/`) |
| `scripting::RegisterAssetRoleForScripts` | `assets::RegisterAssetRoleForScripts` | `engine/assets/assets.hpp` |
| `engine::ecs::InitializeRemoteAPI`, `RestPortEnv`, `kRestPortEnv`, `kRestApiEnabled` | the same names in `engine::` | `engine/app/flecs_remote.hpp` (was `engine/ecs/`) |
| `SceneBase::HandleInput(world, input)` | `HandleInput(world)` | read Actions: `input::GetAction(world, "back").pressed` |
| `SceneBase::DrawUI(world, input, list)` | `DrawUI(world, list)` | |
| `input::kDebugRenderKey` | `input::kDebugDrawAction` | an Action now: `input::GetAction(world, input::kDebugDrawAction).pressed` |

A game that includes `engine/engine.hpp` needs no include change, except for two headers it doesn't cover:
`flecs_remote.hpp` and `jolt_module.hpp`. A game started with `RunApp` that takes physics from the `ModuleRegistry` needs
neither.

Any other header inside a folder is internal and can move without an entry here. Include the folder's index header
(`engine/ecs/ecs.hpp`, not `engine/ecs/singletons.hpp`) or `engine/engine.hpp`.

### Behavior

#### `engine_lib` is headless

`game_framework::engine_lib` no longer links Dawn, SDL3, ImGui or miniaudio. `RunApp`, `gfx`, the WebGPU Renderer, the
SDL Window, the ImGui debug UI and the miniaudio backend are in the new `game_framework::engine_presentation`, which
links `engine_lib`. Headers and C++ names don't change.

- A Game Target whose executable calls `setup_game_target` needs no change.
- A test, or any other target, that calls `RunApp` or uses the GPU, SDL, ImGui or miniaudio links
  `game_framework::engine_presentation` too. Without it the link fails on an unresolved symbol:
  `target_link_libraries(my_test PRIVATE game_framework::engine_presentation)`.
- A test that only steps a world stays on `engine_lib` alone and gets the null Window, audio and debug UI.

#### Load functions resolve asset paths

These now resolve the path they are given against the `core::AssetRoot`: `assets::LoadTexture`,
`LoadMesh`, `LoadAnimationSet`, `LoadSurfaceShader`, `LoadSound`, `LoadMusic`, `font::LoadFont`, `assets::UsePath`,
`assets::FindPathAsset`, `ui::SetDefaultClickSound`, `level::LoadLevel`, `ScriptComponent::source_path`,
`CollisionShape::mesh_path`, `SpriteAtlas::texture_path` and the script setters (`SetAlbedo`, `SetMesh`, ...).

- Drop the call around a path you load:
  `assets::LoadTexture(world, assets::ResolveAsset(world, "ui/a.png"))` → `assets::LoadTexture(world, "ui/a.png")`.
- To open a file yourself, call `core::ResolvePath(world.get<core::AssetRoot>(), "data/crops.json")`.
- An absolute path, or one already under the `AssetRoot`, is used as it is. **A path relative to the working directory no
  longer loads**: write it relative to the asset folder, or make it absolute.
- `CollisionShape::mesh_path`, `SpriteAtlas::texture_path` and `ScriptComponent::source_path` set from level JSON keep the
  path as the level wrote it. They used to hold the resolved one.

#### AI files in level JSON are asset paths

`"file"` of `behavior_tree`, `fsm_agent` and `utility_agent`, and `"actions_file"` of `goap_agent`, resolve against the
`AssetRoot`, like every other path in a level. They used to be relative to the working directory.

- Drop the `assets/` prefix: `"file": "assets/ai/guard_fsm.json"` → `"file": "ai/guard_fsm.json"`. The compiler can't
  find these: search the game's levels for `"assets/`.
- One left as it was doesn't open. The log names the path it tried, which has `assets/assets/` in it.

#### Script constructors and view fields take neutral types

`scripting::RegisterObjectConstructorForScripts` takes a list of `ScriptMethodParam`, as methods and functions do, and
`ScriptTypeField` a name and a `ScriptValueType`. Both used to take AngelScript source.

- `"float x, float y"` →
  `{{.type = ScriptValueType::MakeFloat(), .by_reference = false, .name = "x"}, {.type = ScriptValueType::MakeFloat(), .by_reference = false, .name = "y"}}`.
- `{.decl = "bool walkable", .offset = o}` →
  `{.name = "walkable", .type = ScriptValueType::MakeBool(), .offset = o}`.
- A script backend of your own changes the matching parameter of `IScriptBackend::RegisterObjectConstructor`.

#### `save::Write` says whether it saved

`save::Write` and `settings::SaveSettings` return `bool`: false when the disk or the browser's storage is full, the slot
name is invalid, or the world has no save backend. Existing calls compile as they are; check the result where the player
should hear about it. A save backend of your own returns it from `ISaveBackend::Write`.

#### Modules import into a bare world on their own

A module registers the tags it puts on its systems, so a test or a server with a plain `flecs::world` needs no set-up
before importing one. Drop the `SceneManagementModule` import and the `world.component<ecs::Pausable>()` calls that were
only there for that. `particles` and `tilemap` still need the `RenderModule`.

- Calling `ScriptingModule::Import<Backend>` in a world that has a script backend keeps the one it has. It used to replace
  it with one that was never started.

#### `assets::LoadPathAsset` passes `fill` the resolved path

For a module that makes its own Asset kind: `fill` is now `void(flecs::entity asset, const std::string& file)`. Read
`file`, not the path you passed in.

#### `assets::LoadMesh` makes a model's materials in every world

`assets::Material` belongs to the `AssetsModule`, so a world with no `RenderModule` (a server, a test) also gets a model's
material and image Assets. They used to be skipped there, and each `MeshPart::material` was 0.

#### The built-in debug panels are a module of their own

`EngineContext` imports `dev_panels::DevPanelsModule`, so a game started with `RunApp` changes nothing. A world that
imports `debug::DebugModule` by itself no longer gets the panels, nor the system that hands the debug UI to the
`RenderFrame`: import `DevPanelsModule`, which imports the debug module too.

#### Grid movement walks by an axis, not by keys

`tilemap::RegisterGridMovementSystems` no longer reads WASD and the arrow keys: **a player that isn't given an axis
stands still**. Each Frame, write the direction to `GridMover::axis` on the `PlayerControlled` entity, in grid directions
(x is +X, y is +Z). A system in `PostLoad`, a child of the scene's root, keeps the old behavior:

```cpp
world.system<tilemap::GridMover>("PlayerMoveAxis")
	.with<tilemap::PlayerControlled>()
	.kind(flecs::PostLoad)
	.each([](const flecs::entity player, tilemap::GridMover& mover) {
		const glm::vec2 move = input::GetAction(player.world(), "move").axis;
		mover.axis = {-move.x, move.y}; // the keys used to assume a camera with +Z up the screen
	})
	.child_of(sceneRoot);
```

`"move"` is an `axis2d` Action of the game's Action Map (`src/engine/input/README.md`) with both sets of keys bound.

#### Scenes read Actions, not `InputState`

`SceneBase::HandleInput` and `DrawUI` no longer get the `InputState`. An override written without `override` still
compiles and is **never called**. Declare the keys as Actions in an asset, load it once in the game's module with
`input::LoadActions(world, "input/actions.json")`, and read them by name (`src/engine/input/README.md`, "Action Map"):

```cpp
// Old: void HandleInput(const flecs::world& world, const input::InputState& input) override
//      if (input.keys[input::KeyCode::Escape].pressed) { ... }
void HandleInput(const flecs::world& world) override {
	if (input::GetAction(world, "back").pressed) { ... }
}
```

To move a scene over later, get the old argument with `world.get<input::InputState>()`; it reads as before.

Two things that came with the parameter are gone: `engine/scene/scene.hpp` no longer includes `engine/input/input.hpp`,
and `SceneModule` no longer registers `InputState`. A bare test world that uses it imports `input::InputModule` or calls
`world.component<input::InputState>()`.

#### The UI reads the pointer once per Frame

Widgets read the `ui::UIPointer` singleton, filled from the `ui_click` and `ui_scroll` Actions as each Frame starts.
Players see no difference. A test that wrote the mouse into `input::RawInput` and ran one UI system now writes
`input::InputSample` and runs a whole Frame.

### Flecs paths

Full component paths, as the Remote API, `tools/flecs-api.js` and saved Explorer queries use them.

| Old | New |
|-----|-----|
| `engine.scene.GameScene`, `engine.scene.MenuScene` | `engine.ecs.GameScene`, `engine.ecs.MenuScene` |
| `engine.scene.SceneManagementModule.Paused` | `engine.ecs.Paused` |
| Anything else under `engine.scene.SceneManagementModule` | the same name under `engine.scene.SceneModule` |
| Anything under `engine.assets.AssetModule` | the same name under `engine.assets.AssetsModule` |
| Anything under `engine.profiling.ProfilerModule` | the same name under `engine.profiling.ProfilingModule` |
| Anything else under `engine.debug.DebugUiModule` | the same name under `engine.debug.DebugModule` |
| `engine.debug.DebugUiModule.EngineDebugPanel`, `SystemStatsPanel`, `GpuTimingsPanel`, `DebugUiFinish` | the same names in `engine.dev_panels.DevPanelsModule` |
| `engine.ui.UIModule.UIDrawList` | `engine.ui.UIModule.DrawList` |
| `engine.render.RenderModule.Material`, and the other material types above | `engine.assets.AssetsModule.Material`, and so on |
| `engine.spatial.SpatialModule.RigidBody` | `engine.physics.PhysicsModule.RigidBody` |
| `engine.ui.UIModule.Blackboard` | `engine.core.CoreModule.Blackboard` |
| `engine.window.WindowModule.AssetRoot` | `engine.core.CoreModule.AssetRoot` |
