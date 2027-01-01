# ECS Components, Singletons & Tags

The conventions for components, tags, singletons and reflection are in
[CODING_STANDARDS.md](../CODING_STANDARDS.md#ecs-flecs-4x). This page catalogues what exists.

## Core transforms (`engine::spatial`, `src/engine/spatial/spatial_components.hpp`)

| Component        | Fields                                          | Notes                                                                                                                                                                                                                                                                              |
|------------------|-------------------------------------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `Transform`      | `position`, `rotation` (Euler radians), `scale` | **Authored source** — author only this component; do not hand-write `WorldTransform`. Local-to-parent (plain data).                                                                                                                                                                |
| `WorldTransform` | `position`, `orientation` (quat), `scale`, `matrix` | **Computed/canonical** — seeded from `Transform` on every set via the `TransformSeedWorldTransform` observer, then owned exclusively by `TransformPropagation` (parented/local entities) or the physics backend (dynamic bodies). Render/physics read `matrix`. |

Both are reflected in `EngineContext` and registered for scripting, so any renderable/physical entity shares one
transform vocabulary. **Important**: author only `Transform`; `WorldTransform` is auto-seeded and kept in sync by the
engine. Hand-authoring `WorldTransform` is error-prone and will be overwritten.

## Singletons

| Singleton                           | Module    | Purpose                                                                                                       |
|-------------------------------------|-----------|---------------------------------------------------------------------------------------------------------------|
| `ecs::RngState`                     | ecs       | Deterministic splitmix64 RNG (`Next`, `NextFloat`, `NextRange`, `NextFloatRange`, `Chance`, `WeightedIndex`). |
| `window::FrameClock`                | window    | `dt`, `time` and `fps` as the Window measured them.                                                           |
| `window::Canvas`                    | window    | The Canvas `width` and `height`, fixed when the Window opens.                                                 |
| `core::AssetRoot`                   | core      | The directory asset paths resolve against.                                                                    |
| `window::WindowState`               | window    | The window's size in pixels and its focus; the window events are raised on it.                                |
| `window::WindowSettings`            | window    | Fullscreen and Frame rate a game asks for; applied at the next poll.                                          |
| `window::QuitRequest`               | window    | Ends the main loop while `wanted`; a `CloseRequested` handler clears it to stay open.                         |
| `audio::AudioBackendSingleton`      | audio     | Owns the audio backend, never null; games call `audio::PlaySound` and friends.                                |
| `debug::DebugUiSingleton`           | debug     | Owns the debug UI, never null; panels reach it with `debug::GetDebugUi(world)`.                               |
| `render::RendererRef`               | render    | Non-owning `IRenderer*`, null in a world nothing draws; gates drawing-only setup.                              |
| `EngineContextRef`                  | engine    | Non-owning `EngineContext*` for world-only module ctors.                                                      |
| `input::InputState`                 | input     | Full keyboard/mouse state for the current frame.                                                              |
| `render::Environment`               | render    | The light from all around: a gradient, or an `.hdr` through `EnvironmentImage`. Singleton, per level.         |
| `render::PostProcess`               | render    | A level's exposure, tone curve and bloom; removed with its scene.                                             |
| `assets::AssetRegistry`             | assets    | Path-to-Asset map and the `assets` root (ADR 0012).                                                           |
| `save::SaveRegistry`                | save      | Schema of what persists and how.                                                                              |
| `level::LevelRegistry`              | level     | Component/singleton JSON loader callbacks.                                                                    |
| `scripting::ScriptBackendSingleton` | scripting | Owns the active scripting backend.                                                                            |
| `noise::NoiseRegistry`              | noise     | Named generator factories; call `GetSampler(name, seed)` to create an isolated `NoiseSampler`.                |
| `noise::NoiseConfig`                | noise     | Active algorithm name + seed for scripting globals (`Noise_SetAlgorithm`, `Noise_SetSeed`).                   |

Access pattern is uniform: `world.get<T>()` for read, `world.get_mut<T>()` for write.

## Tags

| Tag                                    | Applied to                         | Meaning                                                            |
|----------------------------------------|------------------------------------|--------------------------------------------------------------------|
| `ecs::Pausable`                        | a **system**                       | Excluded from the paused pipeline (simulation stops while paused). |
| `ecs::GameScene`, `ecs::MenuScene` | **systems** (filter) and pipelines | Scene scoping; a scene pipeline uses `.without<OtherScene>()`.     |
| `scene::Active`                        | a **scene entity**                 | Marks the one active scene (`flecs::Exclusive`).                   |
| `ecs::Paused`                        | the **world**                      | Switches the active scene to its paused pipeline.                  |
| `ui::UIClickRequest`                   | a **Button entity**                | Fires that button's click programmatically.                        |
| `timer::TimerExpired`                  | a timer entity                     | Marker for expiry.                                                 |
| `input::InputEnabled`                  | filter                             | Gate systems that require input.                                   |

## Component catalog by module

Deep field-level docs live in each module's README; this is the map of *which components exist where*.

### render (`src/engine/render/render_components.hpp`)

Shapes: `CubePrimitive`, `SpherePrimitive`, `QuadPrimitive`, `CapsulePrimitive`, and the `UseMesh` Asset Role (an
exclusive pair to a mesh Asset, see `src/engine/assets/README.md`). Material/appearance
(`src/engine/assets/material.hpp`): `Material`, the `UseShader`
Asset Role (a pair to a Surface Shader Asset), and the texture Asset Roles `Albedo`, `NormalMap`, `OrmMap`, `EmissiveMap`
(exclusive pairs to texture Assets); the Renderer keeps the GPU copies of those Assets itself (a Surface Shader is data
only for now). Sprite atlases: `SpriteAtlas` (texture path + pixel dimensions; an atlas entity also
carries an `Albedo` pair and `Material` directly so it serves as a material source). Lights: `Environment` (singleton, whose
entity holds the `EnvironmentImage` Asset Role), `DirectionalLight`,
`PointLight` and `SpotLight` (any number; clustered). `PostProcess` (singleton): a level's exposure, tone curve and bloom.
View: `Camera` (+ an `ecs::Transform` as the eye). `CameraFollow` + `(FollowTarget, entity)` moves the camera to track an entity.

**Relationships & linkage**:

- `RenderWith` — relationship from a renderable entity to a **material entity**. The material entity carries `Material`,
  its texture and shader pairs (`Albedo`, ..., `UseShader`), and is resolved transparently via scripts (see `ScriptTraversal`
  below).
- `Albedo`, `NormalMap`, `OrmMap`, `EmissiveMap`, `UseShader` — Asset Roles: exclusive relationships from a material
  to a texture or shader Asset, inherited by prefab instances. Each pair is one user of the Asset, destroyed with its
  last user (`assets/material.hpp`). `UseMesh` (render) and `UseAnimationSet` (animation) are the same for a model and its clips.
- `UseSpriteAtlas` — relationship from a sprite consumer (e.g., a tilemap) to a `SpriteAtlas` entity. An observer
  automatically wires `RenderWith` from the consumer to the atlas entity, so the consumer's mesh render uses the
  atlas as its material source.
- `LookAt` — relationship from a camera or a `SpotLight` to a target entity. `ExtractView` reads the target's `WorldTransform` to aim
  the camera; if unset, falls back to the camera's forward vector. `ExtractLights` does the same for a spot light.

**ScriptTraversal**: Material-related components (`Material`) are tagged with
`(ScriptTraversal, RenderWith)`. This tells the scripting backend to navigate through `RenderWith` when `GetMaterial()`
is called from a script and the component is not found directly on the host entity — allowing scripts
to work transparently regardless of whether material data lives on the entity or its linked material child. A material's
Asset Roles are reached the same way, with `entity.GetAlbedo()` / `entity.SetAlbedo(path)` and their like for the other
roles.

### physics (`src/engine/physics/physics_components.hpp`)

`RigidBody`, `CollisionShape`, `PhysicsVelocity`, and the request/override components
`PhysicsForce`, `PhysicsImpulse`, `PhysicsVelocityOverride`. Enums (`MotionType`, `ShapeType`) live in
`physics_types.hpp`. Requires a `Transform`/`WorldTransform`.

### ui (`src/engine/ui/ui_components.hpp`)

`UIRect` (every UI entity), `UIElement` (z-index/visible), visuals `Panel`/`Label`/`Button`/
`ProgressBar`/`Spinner`, layout/behaviour `Stack`/`ScrollRect`/`Modal`/`OnClick`, and the deferred render types
(`DrawCommand`, `DrawList`). See [ui.md](ui.md).

### audio (`src/engine/audio/audio_components.hpp`)

`SoundEffect` (`playing`/`min_gap`/`pitch_spread`, `Fire()`), `Music` (`loop`/`volume`/`playing`), each naming its sound /
music Asset through a `(UseSound, sound)` / `(UseMusic, music)` pair. The module keeps each Asset's backend handle on it
(`SoundHandle` / `MusicHandle`). Singleton `AudioMix` (`music_gain`/`effects_gain`): each channel's master gain.

### timer (`src/engine/timer/timer_components.hpp`)

`Timer` (one-shot/repeat), `Cooldown` (`Ready()`), `Tween` (`EasingType` easing), tag `TimerExpired`.

### particles (`src/engine/particles/particles_components.hpp`)

`ParticleEmitter` (rate/lifetime/speed/spread/direction/colour) and `Particle`. A particle reuses
`WorldTransform` + `SpherePrimitive` + `Material`, so the render systems draw it with no new code.

### settings (`src/engine/settings/settings_registry.hpp`, `audio_settings.hpp`)

Singleton `SettingsRegistry` (save slot, registered sections, the slot's last-read document) and the built-in section
singleton `AudioSettings` (music/effects volume and mute). A game registers its own sections the same way.

### input (`src/engine/input/input_components.hpp`)

`InputState` singleton (`keys[512]`, `MouseState`), `KeyState`, `MouseState`, the `KeyCode`
namespace, tag `InputEnabled`.

The Action Map (`src/engine/input/actions.hpp`): `Action` (kind, magnitude), `ActionValue`, `ActionBindings` and the
optional `ActionOverride`, on one entity per Action under `engine::input::actions`. Events `ActionPressed` and
`ActionReleased` are raised on that entity.

### scene (`src/engine/scene/scene_components.hpp`)

`SceneId` (enum), `SceneComponent` (holds the `Scene` instance), tags `GameScene`/`MenuScene`/
`Active`/`Paused`. See [scenes.md](scenes.md).

### scripting (`src/engine/scripting/script_component.hpp`)

`ScriptComponent` (`source_path` **xor** `inline_source`, backend-owned `instance`), enum `ScriptTickPhase`. See [scripting-api.md](scripting-api.md).

### tilemap (`src/engine/tilemap/tilemap_components.hpp`)

`Tilemap` (grid of tile IDs, width/height, tile size, pixels per world unit), `TileSet` (registry of tile
descriptors keyed by ID), `TilemapSpec` (the "recipe" for a tilemap — dimensions, fill tile, and painting ops),
`TileDescriptor` (id/name/color/tex_coords/walkable/callbacks), `GridPosition` (entity's current tile x/z),
`TileCallbackState` (internal transition tracking), `TilemapViewport` (viewport-sized ring-buffer streaming),
relationship `UseRegistry` (tilemap → registry entity carrying `TileSet`), and **tag** `TilemapFollowTarget` (marks the
entity that the viewport centers on — typically the player, but decoupled from any specific follower). See [tilemap
README](../src/engine/tilemap/README.md).

**Rendering**: Tilemaps compose a `TileSet` (via `UseRegistry` ref) and a sprite atlas (via `UseSpriteAtlas` ref,
pointing to a render module `SpriteAtlas` entity). The `TilemapMeshBuilder` observer watches for `Tilemap` and bakes
the grid geometry + UVs into a runtime mesh Asset it points at through `UseMesh`, using the tileset descriptors for tile properties and the sprite atlas
for texture coordinates.

## Registering a new component

1. Define a plain-data struct in the module's `*_components.hpp`.
2. Reflect it in the module constructor: `world.component<T>().member<...>("field")...`.
3. (Optional) Expose to scripts: `scripting::RegisterComponentForScripts(world, world.component<T>())`.
4. Add/consume it in a system or observer.

Because CMake uses `GLOB_RECURSE`, a new `.cpp` is auto-discovered — no build-file edit needed.
