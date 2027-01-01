# Script API Reference

Complete catalogue of types, globals, component accessors, methods, and constants exposed to
AngelScript by the engine. All registrations are backend-agnostic; the AngelScript backend maps
them to its own type system automatically.

See [scripting-api.md](scripting-api.md) for the registration conventions and lifecycle.

---

## Math / Core (`core_type_scripts.cpp`)

### Value types

| Type   | Fields             | Constructor                                |
|--------|--------------------|--------------------------------------------|
| `vec2` | `float x, y`       | `vec2(float x, float y)`                   |
| `vec3` | `float x, y, z`    | `vec3(float x, float y, float z)`          |
| `vec4` | `float x, y, z, w` | `vec4(float x, float y, float z, float w)` |
| `Rgba` | `uint8 r, g, b, a` | `Rgba(int r, int g, int b, int a)`, each clamped to 0..255 |
| `Rect` | `float x, y, w, h` | —                                          |

### Constants

| Constant       | Value            |
|----------------|------------------|
| `Vec3_Right`   | `vec3(1, 0, 0)`  |
| `Vec3_Up`      | `vec3(0, 1, 0)`  |
| `Vec3_Forward` | `vec3(0, 0, -1)` |

### `Blackboard`

A component holding a key-value store. Behavior trees and widget bindings read and write it. A getter returns
`default` for a key that isn't set.

| Method                          | Returns  |
|---------------------------------|----------|
| `GetFloat(string key, float default)` | `float` |
| `SetFloat(string key, float)`   | `void`   |
| `GetBool(string key, bool default)` | `bool` |
| `SetBool(string key, bool)`     | `void`   |
| `GetString(string key, string default)` | `string` |
| `SetString(string key, string)` | `void`   |

### Math functions

AngelScript's `scriptmath` add-on, for `float` and `double`, with angles in radians: `sin`, `cos`, `tan`, `asin`, `acos`, `atan`,
`atan2(y, x)`, `sinh`, `cosh`, `tanh`, `log`, `log10`, `pow(base, exponent)`, `sqrt`, `ceil`, `floor`, `abs`, `fraction`
(what follows the decimal point) and `closeTo(a, b)`, which takes the difference to allow as a third argument. `fpToIEEE` and
`fpFromIEEE` convert between a number and its bits. There is no `min`, `max` or `clamp`.

---

## Window (`window_module.cpp`)

| Global                       | Returns      | Description                                                                     |
|------------------------------|--------------|---------------------------------------------------------------------------------|
| `GetFrameClock()`            | `FrameClock` | `float dt`, `double time`, `int fps` as the window measured them.               |
| `GetCanvas()`                | `Canvas`     | `int width, height`: the Canvas size, which a resized window doesn't change.    |
| `SetFullscreen(bool wanted)` | `void`       | Asks for fullscreen or a window, from the next frame.                           |
| `SetQuit(bool wanted)`       | `void`       | Quits after this frame, or takes back a quit not yet acted on. No-op in a browser. |

---

## Input (`input_module.cpp`)

### Singleton getter

| Global            | Returns      | Description                            |
|-------------------|--------------|----------------------------------------|
| `GetInputState()` | `InputState` | Snapshot of keyboard/mouse this frame. |

### Methods on `InputState`

| Method                   | Returns | Description                     |
|--------------------------|---------|---------------------------------|
| `IsKeyDown(int key)`     | `bool`  | Key held down this frame.       |
| `WasKeyPressed(int key)` | `bool`  | Key just pressed (rising edge). |
| `IsKeyUp(int key)`       | `bool`  | Key just released.              |

### Actions

| Global                         | Returns       | Description                                                       |
|--------------------------------|---------------|-------------------------------------------------------------------|
| `GetAction(const string &in name)` | `ActionValue` | The Action's `down`, `pressed`, `released` and `axis` this frame. An unknown name is logged and reads as at rest. |

### Cursor lock

| Global                       | Returns | Description                                                                  |
|------------------------------|---------|------------------------------------------------------------------------------|
| `SetCursorLock(bool wanted)` | `void`  | Asks the window to hide and capture the cursor for mouselook, or to free it. |
| `IsCursorLocked()`           | `bool`  | Whether the window holds the lock. A browser grants it on a click and drops it on Esc. |

### Key constants (`Key_*`)

All keyboard codes are available as `Key_<Name>` int constants, e.g. `Key_Space`, `Key_Return`,
`Key_W`, `Key_F1`, `Key_LeftShift`, `Key_NumPad0`. See `input_module.cpp` for the full list.

---

## Spatial (`spatial_module.cpp`)

### Components (via `GetTransform()` / `MutTransform()` etc.)

| Component        | Fields                                        |
|------------------|-----------------------------------------------|
| `Transform`      | `vec3 position, rotation, scale`              |
| `WorldTransform` | `vec3 position, scale; quat orientation; mat4 matrix` |

---

## Audio (`audio_module.cpp`)

### Components

| Component     | Key fields                                                 |
|---------------|------------------------------------------------------------|
| `SoundEffect` | `bool playing`, `float min_gap`, `float pitch_spread`      |
| `Music`       | `bool loop`, `float volume`, `bool playing`                |

The file a `SoundEffect` or `Music` plays is not a field: it is the entity's `UseSound` or `UseMusic` Asset, read and
set with the `Sound` and `MusicTrack` roles ([Asset Roles](#asset-roles-asset_role_scriptshpp)). A new track starts from
the beginning.

### Methods on `SoundEffect`

| Method   | Returns | Description                                  |
|----------|---------|----------------------------------------------|
| `Fire()` | `void`  | Play the sound once (sets `playing = true`). |

### Globals

| Global                   | Returns | Description                                       |
|--------------------------|---------|---------------------------------------------------|
| `PlaySoundHandle(int h)` | `void`  | Play a loaded sound by its asset handle directly. |
| `PlaySound(int h, float pitch, float volume)` | `void` | Play a handle at a pitch (and speed) multiplier and a volume 0..1, scaled by the effects gain; 1 and 1 play it as recorded. |
| `PlaySoundOptions(int h, float min_gap, float pitch_spread)` | `void` | Play a handle with a minimum gap (seconds of world time since its last play; a play inside it is dropped) and a pitch drawn from 1 +/- `pitch_spread`. |
| `FindSound(const string &in name)` | `int` | The handle of the `SoundEffect` entity registered under `name` (its level JSON `name`, else its entity name); -1 when none. |

---

## Asset Roles (`asset_role_scripts.hpp`)

The Asset an entity uses in each role, as methods on `Entity`. Every role has the same three:

| Method                             | Returns  | Description |
|------------------------------------|----------|-------------|
| `Get<Role>()`                      | `string` | The asset path of the Asset in that role, inherited from a prefab too; `""` for none or a runtime Asset. |
| `Set<Role>(const string &in path)` | `void`   | Points the role at the Asset for `path` (an asset path as the level loader resolves it), or removes the entity's own for `""`; a role inherited from a prefab stays. |
| `Set<Role>(Entity asset)`          | `void`   | Points the role at a runtime Asset (below), or removes it for a null `Entity`. An entity that is no Asset is refused with a warning, except in `PostTick` and callbacks, where it can't be told from an Asset just made. The kind isn't checked: an image used as a mesh draws nothing. |

| Role            | What it is                                                                                  | Acts on      |
|-----------------|---------------------------------------------------------------------------------------------|--------------|
| `Albedo`        | The material's base color texture.                                                          | the material |
| `NormalMap`, `OrmMap`, `EmissiveMap` | The material's other textures. Data only for now: drawing ignores them. | the material |
| `SurfaceShader` | The material's Surface Shader. The Renderer draws with it.                                  | the material |
| `Mesh`          | The model the entity draws.                                                                 | the entity   |
| `AnimationSet`  | The clips it plays. Beside a mesh, the model draws skinned.                                 | the entity   |
| `Sound`         | What its `SoundEffect` plays.                                                               | the entity   |
| `MusicTrack`    | What its `Music` streams. `GetMusic()` is the component.                                    | the entity   |
| `Font`          | Its text's font; with none, the world's default font.                                       | the entity   |
| `PanelTexture`  | Its `Panel`'s background; with none, the solid fill.                                        | the entity   |
| `ImageTexture`  | What its `Image` draws; with none, nothing.                                                 | the entity   |
| `ButtonTexture` | Its `Button`'s background; with none, the solid fill.                                       | the entity   |
| `ButtonIcon`    | Its `Button`'s icon.                                                                        | the entity   |

"The material" is the entity the renderer takes the material from: the entity itself when it has its own `Material`, else
its `RenderWith` target, else its parent's, else the entity itself. Several entities may share one, so setting a role through it changes
how all of them look.

### Surface shader inputs (`render_module.cpp`)

What a material sets on its surface shader (`src/engine/render/README.md`, "Surface shaders"), as methods on `Entity`,
acting on the material as above. Each name is checked against the shader's `shaders.json` entry: an unknown one, or a
material whose shader has no entry, logs a warning naming the material and the key, and changes nothing.

| Method                                                       | Returns | Description |
|--------------------------------------------------------------|---------|-------------|
| `SetSurfaceFlag(const string &in flag, bool on)`             | `void`  | Turns one of the shader's own flags on or off. |
| `SetSurfaceParam(const string &in name, const vec4 &in value)` | `void`  | Sets one of the shader's params, as the shader reads it: an `f32` in `x`, a vector in the first components, a color in 0..1 (level JSON writes one in 0..255). A param never set takes the manifest's default. |
| `SetSurfaceTexture(const string &in name, const string &in path)` | `void`  | Binds the texture at `path` (an asset path, as `Set<Role>(path)` takes it) as one of the shader's own textures; `""` unbinds it (the shader reads white). |

---

## Runtime Assets (`runtime_asset_scripts.cpp`)

Images and meshes a script makes, held as an `Entity` and used through a role (`self.SetAlbedo(image)`,
`self.SetMesh(mesh)`).

| Method on the owner                                                        | Returns  | Description |
|----------------------------------------------------------------------------|----------|-------------|
| `CreateImage(int width, int height, const array<Rgba> &in pixels)`         | `Entity` | An image of `width * height` pixels, row by row from the top, read unfiltered (nearest) and repeating. |
| `CreateMesh(const array<vec3> &in positions, const array<int> &in indices)` | `Entity` | A mesh of triangles, three indices each, with up to 65536 vertices; white, with every UV at (0, 0), until written. Its shape is fixed: a new shape is a new mesh. |

| Method on the Asset                                                        | Returns | Description |
|----------------------------------------------------------------------------|---------|-------------|
| `UpdateImage(const array<Rgba> &in pixels)`                                | `void`  | Replaces an image's pixels; same size. |
| `UpdateMeshUVs(const array<vec2> &in uvs)`                                 | `void`  | Replaces a mesh's texture coordinates, one per vertex. |
| `UpdateMeshColors(const array<vec4> &in colors)`                           | `void`  | Replaces a mesh's vertex colors (RGBA, 0..1, sRGB-encoded), one per vertex. |
| `UpdateMesh(const array<vec2> &in uvs, const array<vec4> &in colors)`      | `void`  | Replaces both in one write. |
| `DestroyAsset()`                                                           | `void`  | Destroys it now, removing it from every entity that uses it. |

The entity an Asset was made on owns it: destroying that entity destroys it. A wrong size, an index past the vertices,
or a write to an Asset no script or game made at runtime changes nothing and logs a warning; `CreateImage` and
`CreateMesh` then return a null `Entity` (`GetId() == 0`). In `PostTick` and callbacks, an Asset made there takes writes
only from the next frame.

---

## Physics (`physics_module.cpp`)

### Components (via standard GetT/MutT/AddT)

`PhysicsImpulse`, `RigidBody`, `CollisionShape`, `PhysicsVelocity`, `PhysicsForce`, `PhysicsVelocityOverride`,
`CharacterBody`, `CharacterMove`, `Gravity`, `CharacterState`

`CharacterState.ground_entity` is not exposed to scripts (the binding skips entity-id members); read it through the
REST API. `CharacterMove.velocity` is the field a script writes each frame to walk a character; `CharacterMove.jump_speed` requests a jump. `CharacterBody.push_strength` (newtons, default 0) is how hard the character pushes dynamic bodies it walks into; 0 pushes nothing, and it's read once when the character is created. `Gravity.acceleration` is the entity's gravity, for a character or a dynamic rigid body.

`CollisionShape` fields scripts can set: `type` (an int, use the constants below), `offset`, `mesh_path`.

`RigidBody.layer` and `CharacterBody.layer` are ints (a `Layer_*` constant, or `CollisionLayerIndex("Name")` for a
game's own layer), and `collision_mask` on both is an int of layer bits (`1 << Layer_*`, or `CollisionLayerBit("Name")`);
`CharacterBody.inner_body` is a `bool`.

### Raycasts, shape casts and overlaps (`physics_script_bindings.cpp`)

| Global | Returns | Description |
|---|---|---|
| `Raycast(const vec3 &in origin, const vec3 &in direction, float max_distance, const RaycastFilter &in filter)` | `RaycastHit` | The closest hit; `hit` is `false` on a miss. |
| `RaycastAll(const vec3 &in origin, const vec3 &in direction, float max_distance, const RaycastFilter &in filter)` | `array<RaycastHit>@` | Every hit, one per body, sorted by distance; empty on a miss. |
| `SphereCast(const vec3 &in origin, const vec3 &in direction, float max_distance, float radius, const RaycastFilter &in filter)` | `RaycastHit` | The first body a sphere swept along the ray touches. `distance` is how far its center traveled, `point` the contact point. |
| `CapsuleCast(const vec3 &in origin, const vec3 &in direction, float max_distance, float radius, float height, const RaycastFilter &in filter)` | `RaycastHit` | As `SphereCast`, for an upright capsule (axis along world Y); `height` is its cylinder part, as `CollisionShape.capsule_height`. |
| `OverlapSphere(const vec3 &in center, float radius, const RaycastFilter &in filter)` | `array<Entity>@` | Every entity whose body touches the sphere, once each, sorted by entity id. |
| `OverlapCapsule(const vec3 &in center, float radius, float height, const RaycastFilter &in filter)` | `array<Entity>@` | As `OverlapSphere`, for an upright capsule. |
| `OverlapBox(const vec3 &in center, const vec3 &in half_extents, const RaycastFilter &in filter)` | `array<Entity>@` | As `OverlapSphere`, for an axis-aligned box (C++ can turn it). |

| Value type | Fields |
|---|---|
| `RaycastHit` | `bool hit`, `Entity entity`, `vec3 point`, `vec3 normal`, `float distance` |
| `RaycastFilter` | `uint layer_mask` (default: every layer but `Trigger`), `Entity ignore` (default: the null Entity, ignoring nothing) |

`direction` need not be normalized; a zero direction or `max_distance <= 0` hits nothing. On a miss, `entity` is the
null Entity (`GetName()` returns `""`). Nothing is ignored implicitly: set `ignore` to the host to cast from inside its
own body. A shape that starts touching a body hits it at distance 0; a size `<= 0` hits and overlaps nothing. The
queries see the bodies as of the last finished Tick. See `src/engine/physics/README.md`, "Queries".

```angelscript
RaycastFilter filter;
filter.ignore = self;
filter.layer_mask = (1 << Layer_Enemy) | (1 << Layer_Obstacle);
RaycastHit hit = Raycast(eye, forward, 50.0f, filter);
if (hit.hit) { Print("aiming at " + hit.entity.GetName()); }

RaycastHit[]@ hits = RaycastAll(eye, forward, 50.0f, RaycastFilter());
for (uint i = 0; i < hits.length(); ++i) { Print(hits[i].entity.GetName()); }

// Will a 0.4 m ball fit through? What does a blast of radius 3 reach?
RaycastHit blocked = SphereCast(eye, forward, 10.0f, 0.4f, filter);
Entity[]@ caught = OverlapSphere(blast_center, 3.0f, filter);
```

### Layer constants

The built-in layers. A mask bit (`collision_mask`, `RaycastFilter.layer_mask`) is `1 << Layer_<Name>`.

| Constant         | Value |
|------------------|-------|
| `Layer_Default`  | 0     |
| `Layer_Player`   | 1     |
| `Layer_Enemy`    | 2     |
| `Layer_Obstacle` | 3     |
| `Layer_Trigger`  | 4     |

A game's own layers (registered in C++ or a level's `collision_layers` singleton, see `src/engine/physics/README.md`,
"Collision layers") have no constants, since they're registered at runtime. Look them up by name, which works for the
built-in ones too (case-insensitively):

| Global | Returns | Description |
|---|---|---|
| `CollisionLayerIndex(const string &in name)` | `int` | The layer's index, for `RigidBody.layer` / `CharacterBody.layer`; `-1`, with an error logged, for an unknown name. |
| `CollisionLayerBit(const string &in name)` | `int` | The layer's mask bit, for `collision_mask` and `RaycastFilter.layer_mask`; `0`, with an error logged, for an unknown name. |

```angelscript
RaycastFilter pickups;
pickups.layer_mask = CollisionLayerBit("Pickup");
Entity[]@ nearby = OverlapSphere(self_position, 2.0f, pickups);
```

### Motion constants

`RigidBody.motion_type`. Setting it after the body exists doesn't change the body yet (#64), so choose it before the
body is built.

| Constant           | Value |
|--------------------|-------|
| `Motion_Static`    | 0     |
| `Motion_Kinematic` | 1     |
| `Motion_Dynamic`   | 2     |

### Shape constants

| Constant           | Value |
|--------------------|-------|
| `Shape_Box`        | 0     |
| `Shape_Sphere`     | 1     |
| `Shape_Capsule`    | 2     |
| `Shape_Cylinder`   | 3     |
| `Shape_ConvexHull` | 4     |
| `Shape_Mesh`       | 5     |
| `Shape_Compound`   | 6     |

### Projection constants

`Camera.projection`.

| Constant                  | Value |
|---------------------------|-------|
| `Projection_Perspective`  | 0     |
| `Projection_Orthographic` | 1     |

### PathFollowMode constants

`PathFollow.mode`.

| Constant                         | Value |
|----------------------------------|-------|
| `PathFollowMode_SteeringTarget`  | 0     |
| `PathFollowMode_Kinematic`       | 1     |
| `PathFollowMode_Direct`          | 2     |

### UI enum constants

`Label.align` takes `TextAlign_*`; `Stack.direction` takes `StackDirection_*`.

| Constant                    | Value |
|-----------------------------|-------|
| `TextAlign_Left`            | 0     |
| `TextAlign_Center`          | 1     |
| `TextAlign_Right`           | 2     |
| `StackDirection_Vertical`   | 0     |
| `StackDirection_Horizontal` | 1     |

---

## Scene (`scene_module.cpp`)

### Globals

| Global          | Returns | Description                                     |
|-----------------|---------|-------------------------------------------------|
| `PauseScene()`  | `void`  | Pause the active scene (adds `Paused` tag).     |
| `ResumeScene()` | `void`  | Resume the active scene (removes `Paused` tag). |

---

## Timer (`timer_module.cpp`)

### Components (via GetTimer/MutTimer/AddTimer etc.)

| Component  | Key fields                                                        |
|------------|-------------------------------------------------------------------|
| `Timer`    | `float duration, remaining; bool expired, repeat`                 |
| `Cooldown` | `float duration, remaining`                                       |
| `Tween`    | `float from, to, duration, elapsed, value; bool done; int easing` |

### Methods on `Cooldown`

| Method    | Returns | Description                 |
|-----------|---------|-----------------------------|
| `Ready()` | `bool`  | True when `remaining <= 0`. |

### Easing constants

| Constant               | Value |
|------------------------|-------|
| `Easing_Linear`        | 0     |
| `Easing_EaseInQuad`    | 1     |
| `Easing_EaseOutQuad`   | 2     |
| `Easing_EaseInOutQuad` | 3     |
| `Easing_SmoothStep`    | 4     |
| `Easing_EaseInCubic`   | 5     |
| `Easing_EaseOutCubic`  | 6     |
| `Easing_EaseInOutCubic`| 7     |
| `Easing_EaseOutBack`   | 8     |
| `Easing_EaseOutElastic`| 9     |

`EaseOutBack` and `EaseOutElastic` overshoot 1 before settling.

---

## Render (`render_module.cpp`)

### Components (via GetMaterial/MutMaterial etc.)

`Camera`, `CameraFollow`, `CubePrimitive`, `SpherePrimitive`, `QuadPrimitive`, `CapsulePrimitive`,
`DirectionalLight`, `PointLight`, `SpotLight`, `Material`, `SpriteAtlas`, `AnimationPlayer`

`PointLight.range` is where the light ends, in world units; it falls off smoothly to zero there. 0 (the default) derives
it from `constant`, `linear`, `quadratic` and `intensity`. Give a light a small range when a scene has many. With
`casts_shadows` on it casts shadows; as with any light, the most important few in view do at once.

`SpotLight` has `PointLight`'s fields and a cone: `inner_angle` and `outer_angle`, in degrees from its axis to its side
(20 and 30; the outer one up to 80). It shines along the entity's forward, -Z, so a script aims it with
`Transform.rotation` (radians), unless the level gives it a `look_at`. With `casts_shadows` on it casts shadows.

`Material.metallic` and `roughness` go from 0 to 1. `emissive` is a color, `emissive_strength` multiplies it.
`normal_scale` leans the bumps of a normal map more or less, and `occlusion_strength`, from 0 to 1, is how much of an ORM
map's occlusion counts; both are 1 by default. On a model these six come from its file's materials instead (`src/engine/render/README.md`).

### Globals

| Global                                                         | Returns | Description                                                                                                          |
|----------------------------------------------------------------|---------|----------------------------------------------------------------------------------------------------------------------|
| `DrawLine3D(const vec3 &in from, const vec3 &in to, const Rgba &in color)` | `void`  | Draws a one-pixel world-space line this frame, depth-tested so geometry in front hides it. Call it every `Tick` to keep it shown. |
| `SetHidden(Entity entity, bool hidden)`                        | `void`  | Adds (`true`) or removes (`false`) the `Hidden` tag: `entity` and everything under it stop drawing, their lights included. Systems, physics and audio carry on. |
| `GetEnvironment()`, `SetEnvironment(const Environment &in value)` | `Environment`, `void` | The light from all around: `Rgba sky`, `horizon`, `ground`, `float intensity`, `rotation`, `bool draw_background`. |
| `GetEnvironmentImage()`, `SetEnvironmentImage(const string &in path)` | `string`, `void` | The `.hdr` file the `Environment` takes its light from instead of its three colors, as a level writes it (`"textures/sky.hdr"`). `""` for the colors. |
| `GetPostProcess()`, `SetPostProcess(const PostProcess &in value)` | `PostProcess`, `void` | `float exposure`, `tone_desaturation`, `bloom`. |

The getters return a copy, with the engine's defaults when nothing has set one: change it, then set it back. Leaving the
scene resets all three. Changing `Environment`'s colors or `rotation` makes the Renderer filter its reflections again that
Frame; `intensity` and everything in `PostProcess` cost nothing to animate.

---

## Font (`font_module.cpp`)

### Globals

| Global                                                     | Returns  | Description |
|------------------------------------------------------------|----------|-------------|
| `MeasureText(Entity entity, const string &in text, float size)` | `float` | The width in pixels of `text` (UTF-8) at `size` pixels in `entity`'s font: its `UseFont` font Asset, else the world's default font. Real widths headless too. |

---

## Save (`save_module.cpp`)

### Globals

The save slots (`save_slots.hpp`): a string kept under a name, through the world's save backend (a file per slot on
desktop, a `localStorage` entry on the web, nowhere in a headless world). A slot name must not be empty or hold `/`,
`\` or `..`: an invalid name writes nothing and reads as missing.

| Global                                                | Returns          | Description |
|-------------------------------------------------------|------------------|-------------|
| `WriteSave(const string &in name, const string &in data)` | `void`       | Keeps `data` (usually JSON) under the slot `name`, replacing what was there. |
| `ReadSave(const string &in name)`                     | `string`         | The slot's contents; `""` for a missing slot. |
| `HasSave(const string &in name)`                      | `bool`           | Whether the slot exists. |
| `DeleteSave(const string &in name)`                   | `void`           | Removes the slot; a missing one is a no-op. |
| `ListSaves()`                                         | `array<string>@` | Every slot's name, sorted. |

---

## UI (`ui_module.cpp`)

### Components (via GetButton/MutButton etc.)

`UIRect`, `UIElement`, `Panel`, `Image`, `Button`, `ProgressBar`, `Spinner`, `Stack`, `ScrollRect`, `Modal`

### Value types

| Type        | Fields                                      | Used by                                   |
|-------------|---------------------------------------------|-------------------------------------------|
| `NineSlice` | `float left, top, right, bottom, bool tile` | `Panel.nine_slice`, `Button.nine_slice`   |

### Image fit constants

`Image.fit` is an int.

| Constant         | Value |
|------------------|-------|
| `FitMode_Stretch`| 0     |
| `FitMode_Fit`    | 1     |
| `FitMode_Fill`   | 2     |
| `FitMode_Tile`   | 3     |

A UI texture is an Asset Role of the element: `PanelTexture`, `ImageTexture`, `ButtonTexture` or `ButtonIcon`
([Asset Roles](#asset-roles-asset_role_scriptshpp)).

### Callback globals

| Global                        | Description                                             |
|-------------------------------|---------------------------------------------------------|
| `SetOnClick(Entity btn, @fn)` | Bind a script callback to a `Button`'s onClick handler. |

Callback signature: `void MyClick(Entity button)`

---

## AI (`ai/*_module.cpp`)

### Components

`BehaviorTree`, `FSMAgent`, `GOAPAgent`, `SteeringAgent`, `SteeringTarget`, `UtilityAgent`

### `BehaviorTree` status constants

| Constant           | Value |
|--------------------|-------|
| `BTStatus_Invalid` | 0     |
| `BTStatus_Running` | 1     |
| `BTStatus_Success` | 2     |
| `BTStatus_Failure` | 3     |

---

## Graph (`graph_module.cpp`)

### Components

`NodeId`, `GraphNode`, `GraphEdgeWeight`

---

## Particles (`particles_module.cpp`)

### Components

`ParticleEmitter`, `Particle`

---

## Noise (`noise_module.cpp`)

### Value types

| Type                 | Constructor                                         | Fields                                       |
|----------------------|-----------------------------------------------------|----------------------------------------------|
| `FractalNoiseParams` | `FractalNoiseParams(int octaves, float p, float l)` | `int octaves; float persistence, lacunarity` |

### Reference handle: `NoiseSampler@`

Obtained via `GetNoiseSampler()`. Owns an isolated generator instance seeded from `NoiseConfig`.

| Method                                                         | Returns | Description      |
|----------------------------------------------------------------|---------|------------------|
| `Sample2D(const vec2 &in pos)`                                 | `float` | 2D noise sample. |
| `Sample3D(const vec3 &in pos)`                                 | `float` | 3D noise sample. |
| `FractalNoise2D(const vec2 &in, const FractalNoiseParams &in)` | `float` | FBM 2D.          |
| `FractalNoise3D(const vec3 &in, const FractalNoiseParams &in)` | `float` | FBM 3D.          |

### Globals

| Global                                                         | Returns         | Description                                                                     |
|----------------------------------------------------------------|-----------------|---------------------------------------------------------------------------------|
| `GetNoiseSampler()`                                            | `NoiseSampler@` | Fresh handle for active algorithm + seed.                                       |
| `Noise2D(const vec2 &in pos)`                                  | `float`         | Quick 2D sample via active algorithm.                                           |
| `Noise3D(const vec3 &in pos)`                                  | `float`         | Quick 3D sample.                                                                |
| `FractalNoise2D(const vec2 &in, const FractalNoiseParams &in)` | `float`         | FBM 2D shorthand.                                                               |
| `FractalNoise3D(const vec3 &in, const FractalNoiseParams &in)` | `float`         | FBM 3D shorthand.                                                               |
| `Noise_SetAlgorithm(string name)`                              | `void`          | Switch active algorithm (`"perlin"`, `"simplex"`, `"value"`, `"worley_f1"`, …). |
| `Noise_SetSeed(int seed)`                                      | `void`          | Change active seed (0–9999).                                                    |

> **Note:** All free globals and `GetNoiseSampler()` resolve through `NoiseConfig` (the active
> algorithm name + seed stored as a world singleton). `NoiseScene::Tick` also polls `NoiseConfig`
> to rebuild the visualisation texture when scripts change the algorithm or seed.

> **TODO:** Once the scripting backend gains namespace support (`SetDefaultNamespace`), these will
> move into a `noise` namespace. See [noise/README.md](../src/engine/noise/README.md).

---

## Tilemap (`tilemap_module.cpp`)

### Components

`TileSet`, `Tilemap`, `TilemapSpec`, `TileCallbackState`, `TilemapViewport`, `GridPosition`

### Methods on `TileSet`

| Method               | Returns           | Description                             |
|----------------------|-------------------|-----------------------------------------|
| `CreateTile(int id)` | `TileDescriptor@` | Get or create a tile definition handle. |
