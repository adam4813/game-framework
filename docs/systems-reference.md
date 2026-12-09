# Systems & Observers Reference

Every registered Flecs **system** and **observer**, grouped by module, with its phase, scene scope, and pausability.
This is the authoritative "what runs when" map; see each module README for behavioural detail.

Legend — **Scope**: `all` = untagged (runs in every scene pipeline); `GameScene` = tagged
`.add<scene::GameScene>()`, so it runs in any scene pipeline that does not exclude it — the Game scene **and** the
Tilemap scene (which only excludes `MenuScene`), not only the game scene. **Observers are not pipeline-filtered**: they
fire on component/structural changes regardless of the active scene, so their scope is always `—`. **Pausable**: ✔
carries `ecs::Pausable` (stops while paused), ✘ keeps running, **Tick** carries `ecs::FixedStep`: the fixed step runs it
once per Tick, never in a Frame pipeline, and pause stops it with the whole fixed step (see
[fixed_step](../src/engine/fixed_step/README.md)). **Sample** carries `ecs::FrameSample`: it runs once at the start of
every Frame, before the Ticks, paused or not.

## input (`src/engine/input/input_module.cpp`)

| Name                   | Kind            | Phase        | Scope | Pausable |
|------------------------|-----------------|--------------|-------|----------|
| `InputPoll`            | system `.run()` | `OnLoad`     | all   | Sample   |
| `InputResetFrameState` | system `.run()` | `PostUpdate` | all   | ✘       |

Input polls before everything, the Frame's Ticks included (so systems see fresh state), and clears per-frame flags
after everything (so a key "pressed" edge survives exactly one Frame, and every Tick in it).

## debug (`src/engine/debug/debug_ui_module.cpp`)

| Name               | Kind            | Phase       | Scope | Pausable |
|--------------------|-----------------|-------------|-------|----------|
| `EngineDebugPanel` | system `.run()` | `OnUpdate`  | all   | ✘       |
| `DebugUiDraw`      | system `.run()` | `OnDebugUI` | all   | ✘       |

`InputPoll` withholds input the debug UI captured (`DebugUi::CapturesMouse`/`CapturesKeyboard`).

## scripting (`src/engine/scripting/scripting_module.cpp`)

| Name                       | Kind     | Phase / Event | Scope | Pausable |
|----------------------------|----------|---------------|-------|----------|
| `ScriptComponent.OnSet`    | observer | `OnSet`       | —     | —        |
| `ScriptComponent.OnRemove` | observer | `OnRemove`    | —     | —        |
| `ScriptPreTick`            | system   | `PreUpdate`   | all   | ✔       |
| `ScriptOnTick`             | system   | `OnUpdate`    | all   | ✔       |
| `ScriptPostTick`           | system   | `PostUpdate`  | all   | ✔       |

The `OnSet` observer compiles/instantiates the backend script; `OnRemove` tears it down. Tick systems dispatch directly
through the cached `IScriptInstance*` (no backend lookup in the hot path).

## scene (`src/engine/scene/scene_management_module.cpp`)

| Name                    | Kind     | Phase / Event               | Scope | Pausable |
|-------------------------|----------|-----------------------------|-------|----------|
| `OnSceneComponentAdded` | observer | `OnSet`                     | —     | —        |
| `OnSceneActivate`       | observer | `OnAdd` `Active`            | —     | —        |
| `OnSceneDeactivate`     | observer | `OnRemove` `Active`         | —     | —        |
| `OnPauseStateChanged`   | observer | `OnAdd`/`OnRemove` `Paused` | —     | —        |
| `ActiveSceneTick`       | system   | `OnUpdate`                  | all   | ✘       |
| `ActiveSceneInput`      | system   | `OnUpdate`                  | all   | ✘       |
| `ActiveSceneDebugUI`    | system   | `OnUI`                      | all   | ✘       |
| `ActiveSceneUI`         | system   | `OnUI`                      | all   | ✘       |

## spatial (`src/engine/spatial/spatial_module.cpp`)

| Name                          | Kind             | Phase / Event | Scope     | Pausable |
|-------------------------------|------------------|---------------|-----------|----------|
| `TransformPropagation`        | system `.each()` | `PreStore`    | GameScene | ✘       |
| `TransformSeedWorldTransform` | observer         | `OnSet`       | —         | —        |

**Transform propagation**: Cascades `Transform` (local space) changes to `WorldTransform` (world space) for
parented and root entities. Respects parent matrix when computing world-space values. Runs in `PreStore` so
`WorldTransform` is ready for rendering and physics. Skips rigid bodies (physics backend owns their `WorldTransform`).

**Transform seeding**: When an entity gets its first `Transform` component, the observer seeds its `WorldTransform`
once so entities always have both components.

## physics (`src/engine/physics/physics_module.cpp`)

| Name                            | Kind             | Phase / Event | Scope     | Pausable |
|---------------------------------|------------------|---------------|-----------|----------|
| `PhysicsApplyForces`            | system `.each()` | `OnUpdate`    | GameScene | Tick     |
| `PhysicsApplyVelocityOverrides` | system `.each()` | `OnUpdate`    | GameScene | Tick     |
| `CharacterTeleport`             | system `.each()` | `OnUpdate`    | GameScene | Tick     |
| `PhysicsStep`                   | system `.run()`  | `OnUpdate`    | GameScene | Tick     |
| `PhysicsApplyImpulses`          | system `.each()` | `OnValidate`  | GameScene | Tick     |
| `PhysicsSyncToBackend`          | system `.run()`  | `OnValidate`  | all       | ✘       |
| `PhysicsSyncFromBackend`        | system `.run()`  | `PostUpdate`  | GameScene | Tick     |
| `CharacterSyncFromBackend`      | system `.each()` | `PostUpdate`  | GameScene | Tick     |
| `PhysicsCollisionEvents`        | system `.run()`  | `PostFrame`   | GameScene | ✔       |
| `PhysicsSyncBody`, `PhysicsSyncBodyOnCollisionShape`, `PhysicsSetBodyTransform` | observer | `OnSet` | — | — |
| `PhysicsRemoveBody`             | observer         | `OnRemove`    | —         | —        |
| `PhysicsDebugRender`            | system           | `PreStore`    | —         | ✘       |
| `PhysicsDebugRenderSync`        | system           | `OnUpdate`    | GameScene | —        |

The simulation runs on the Tick: each Tick applies the per-entity request components (`Force`/`VelocityOverride`,
then `Impulse` after the step, for the next one), steps the characters and the world once by the fixed dt, and writes
the result back. `PhysicsCollisionEvents` runs per Frame and delivers the events of every Tick since the last Frame.
Jolt is kept in sync via `OnSet`/`OnRemove` observers.
`PhysicsDebugRender` and `PhysicsDebugRenderSync` exist only in a world whose Platform has a window, and only when
`ENABLE_PHYSICS_DEBUG_RENDERER` is ON and Jolt was built with its debug renderer (not on WASM).

## render (`src/engine/render/render_module.cpp`)

| Name                                                                                            | Kind             | Phase / Event      | Scope     | Pausable |
|-------------------------------------------------------------------------------------------------|------------------|--------------------|-----------|----------|
| `Count<Role>Users` / `Release<Role>Users` (Albedo, NormalMap, OrmMap, EmissiveMap, UseMesh, UseShader) | observer | `OnAdd`/`OnRemove` | —  | —        |
| `SyncTextureCache`                                                                              | system `.run()`  | `PreStore`         | —         | ✘       |
| `SyncMeshCache`, `SyncAnimationSetCache`, `SyncShaderCache`                                     | system `.run()`  | `PreStore`         | —         | ✘       |
| `SyncDynamicMeshCache`                                                                          | system `.run()`  | `PreStore`         | —         | ✘       |
| `Render3DBegin`                                                                                 | system `.run()`  | `OnStore`          | GameScene | ✘       |
| `RenderLightingUpload`                                                                          | system           | `OnStore`          | GameScene | ✘       |
| Draw systems (Cubes, Spheres, Quads, Capsules, Meshes, SkinnedMeshes, DynamicMeshes)            | system           | `OnStore`          | GameScene | ✘       |
| `Render3DEnd`                                                                                   | system `.run()`  | `OnStore`          | GameScene | ✘       |

**Texture Assets**: `assets::RegisterAssetRole<Role>` registers the `Count<Role>Users` / `Release<Role>Users` observers
that refcount a texture Asset by the pairs targeting it; a path Asset is destroyed at zero. `SyncTextureCache` is the
drawing side's pull: it uploads image Assets it hasn't seen, rewrites those whose `version` moved, and frees the GPU
textures of Assets that are gone, before the OnStore draws. `SyncDynamicMeshCache` does the same for runtime mesh
Assets (`assets::CreateMesh`), rewriting their colors and UVs in place when `version` moves.

**Primitive rendering**: `RegisterPrimitiveEnqueuer<T>` registers the system that queues shape `T` into the instanced
batch, culled, reading an inline `Material` and the `Albedo` / `UseShader` pairs per table, or a `RenderWith` material
entity per entity. Models, skinned models and runtime meshes have their own systems (`RenderMeshes`,
`RenderSkinnedMeshes`, `RenderDynamicMeshes`), which find the mesh through the `UseMesh` pair's target.

**Camera**: Camera matrices (`view_matrix`, `projection_matrix`) are **computed on-demand** in `Render3DBegin` from the
camera's `WorldTransform` and its optional `LookAt` target.

## ui (`src/engine/ui/ui_module.cpp`)

| Name                   | Kind            | Phase       | Scope | Pausable |
|------------------------|-----------------|-------------|-------|----------|
| `UILayout`             | system `.run()` | `PreUpdate` | all   | ✘       |
| `UIScrollRectUpdate`   | system          | `OnUpdate`  | all   | ✘       |
| `UISpinnerAnimate`     | system          | `OnUpdate`  | all   | ✘       |
| `UIModalInteraction`   | system          | `OnUpdate`  | all   | ✘       |
| `UIButtonInteraction`  | system          | `OnUpdate`  | all   | ✘       |
| `UIButtonClickRequest` | system          | `OnUpdate`  | all   | ✘       |
| `UIBuildDrawList`      | system `.run()` | `PreStore`  | all   | ✘       |
| `UIRenderDrawList`     | system `.run()` | `OnUIFlush` | all   | ✘       |

UI is untagged and non-pausable so menus keep working while the game is paused. Layout → interaction → build → render
spread across `PreUpdate`/`OnUpdate`/`PreStore`/`OnUIFlush`; overlays push onto the 2D list in `OnUI` between build and
render. See [ui.md](ui.md).

## audio (`src/engine/audio/audio_module.cpp`)

| Name                  | Kind             | Phase / Event | Scope | Pausable |
|-----------------------|------------------|---------------|-------|----------|
| `LoadUsedSound`       | observer         | `OnAdd`       | —     | —        |
| `LoadUsedMusic`       | observer         | `OnAdd`       | —     | —        |
| `UnloadSound`         | observer         | `OnRemove`    | —     | —        |
| `UnloadMusic`         | observer         | `OnRemove`    | —     | —        |
| `StopRemovedMusic`    | observer         | `OnRemove`    | —     | —        |
| `SoundEffectPlayback` | system `.each()` | `OnUpdate`    | all   | ✘       |
| `MusicPlayback`       | system `.each()` | `OnUpdate`    | all   | ✘       |

`SoundEffect::Fire()` sets `playing`; `SoundEffectPlayback` plays once and resets it (one-shot trigger). A sound or
track is an Asset named by a `(UseSound, sound)` / `(UseMusic, music)` pair; `LoadUsedSound` / `LoadUsedMusic` load its
file when a pair first names it and keep the handle on the Asset, and `UnloadSound` / `UnloadMusic` free it with the
Asset. `MusicPlayback` (not Pausable) plays each track at `Music::volume` times
`AudioMix::music_gain`; every sound effect plays at `AudioMix::effects_gain`.

## timer (`src/engine/timer/timer_module.cpp`)

| Name              | Kind             | Phase      | Scope | Pausable |
|-------------------|------------------|------------|-------|----------|
| `TimerAdvance`    | system `.each()` | `OnUpdate` | all   | ✔       |
| `CooldownAdvance` | system `.each()` | `OnUpdate` | all   | ✔       |
| `TweenAdvance`    | system `.each()` | `OnUpdate` | all   | ✔       |

## particles (`src/engine/particles/particles_module.cpp`)

| Name             | Kind             | Phase      | Scope     | Pausable |
|------------------|------------------|------------|-----------|----------|
| `ParticleEmit`   | system `.each()` | `OnUpdate` | GameScene | ✔       |
| `ParticleUpdate` | system `.each()` | `OnUpdate` | GameScene | ✔       |

## settings (`src/engine/settings/settings_module.cpp`)

| Name                    | Kind     | Phase / Event | Scope | Pausable |
|-------------------------|----------|---------------|-------|----------|
| `CommitSettings_<key>`  | observer | `OnSet`       | —     | —        |

`RegisterSettings<T>(world, key, apply)` creates one observer per section (`CommitSettings_audio` for the built-in
section): setting or modifying the singleton applies and saves it.

## tilemap (`src/engine/tilemap/tilemap_module.cpp`)

| Name                 | Kind             | Phase / Event | Scope     | Pausable |
|----------------------|------------------|---------------|-----------|----------|
| `TilemapMeshBuilder` | observer         | `OnSet`       | —         | —        |
| `DestroyTilemapMesh` | observer         | `OnRemove`    | —         | —        |
| `TileCallbackSystem` | system `.each()` | `PostUpdate`  | GameScene | ✔       |

`TilemapMeshBuilder` observes when `Tilemap` is set and composes it with the resolved `TileSet` (via `UseRegistry`
ref) and `SpriteAtlas` (via `UseSpriteAtlas` ref), baking the grid geometry and UV data into a runtime mesh Asset the tilemap points at through `UseMesh`.
`DestroyTilemapMesh` destroys that Asset when the `Tilemap` goes.
`TileCallbackSystem` detects tile transitions for entities with `GridPosition` and fires `onenter`/`onleave`/`within`
callbacks from tile descriptors.

## Service modules (no systems)

`assets`, `level`, and `save` register **no systems** — they own a singleton registry and expose free functions.
See [assets](../src/engine/assets/README.md),
[level](../src/engine/level/README.md), [save](../src/engine/save/README.md).

## Registration conventions

The rules for registering systems and observers (`.each()` vs `.run()`, one `.kind()`, scene scoping, `Pausable`,
observers over polling) are in [CODING_STANDARDS.md](../CODING_STANDARDS.md#systems).
