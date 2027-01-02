# Scene Equivalence Test — Component Coverage

This file catalogs every ECS component in the engine, its meta-registered fields,
and its coverage status in `scene_equivalence_test`. Update it whenever a module adds
or changes components.

Legend:

- ✅ **Tested** — present in all 3 paths (JSON / AngelScript / C++) with 0 mismatches
- ⚠️ **Partial** — tested in JSON + C++ but not AS (e.g. string-only fields, transient state)
- 🚫 **Skip** — runtime/transient/internal; not meaningful to author-compare
- 🔧 **TODO** — testable but not yet added to the fixture
- 🐛 **Bug** — known meta-registration issue (incorrect offsets or wrong field names)

---

## spatial

| Component        | Meta fields                                 | Status | Notes                                      |
|------------------|---------------------------------------------|--------|--------------------------------------------|
| `Transform`      | position(vec3), rotation(vec3), scale(vec3) | ✅     | Authored transform                         |
| `WorldTransform` | position(vec3), orientation(quat), scale(vec3) | 🚫     | Derived from Transform; excluded from diff |
| `WorldTransformOwned` | (tag) | 🚫 | Comes with `RigidBody`; not authored |

---

## networking

| Component               | Meta fields | Status | Notes                                                                          |
|-------------------------|-------------|--------|--------------------------------------------------------------------------------|
| `Replicated`            | (tag)       | ✅     | Tag (`"replicated": {}`); scripts have no binding, the test registers one      |
| `NoMovementReplication` | (tag)       | ✅     | `"replicated": {"movement": false}`                                            |
| `NetworkIdentity`       | id          | 🚫     | Set by networking on a hosting Server and its Clients; not authored            |
| `NoInterpolation`       | (tag)       | 🚫     | Set by a game on a Remote Client's entity that it predicts; not authored       |
| `PlaybackClock`         | tick, delay | 🚫     | Singleton networking writes in a joined Remote Client; not authored              |

---

## render

| Component          | Meta fields                                                                                                               | Status | Notes                                                                                |
|--------------------|---------------------------------------------------------------------------------------------------------------------------|--------|--------------------------------------------------------------------------------------|
| `Camera`           | up(vec3), fov, aspect_ratio, near_plane, far_plane                                                                        | ✅     |                                                                                      |
| `CameraFollow`     | offset(vec3), smoothing, use_bounds, bounds_min(vec3), bounds_max(vec3)                                                   | ✅     | Authored on TestCamera; the `FollowTarget` relationship is not compared              |
| `CubePrimitive`    | size(vec3)                                                                                                                | ✅     |                                                                                      |
| `SpherePrimitive`  | radius                                                                                                                    | ✅     |                                                                                      |
| `QuadPrimitive`    | size(vec2)                                                                                                                | ✅     |                                                                                      |
| `CapsulePrimitive` | radius, height                                                                                                            | ✅     |                                                                                      |
| `PointLight` | color(Rgba), intensity, constant, linear, quadratic, range, casts_shadows | ✅     |                                                                                      |
| `SpotLight` | color(Rgba), intensity, constant, linear, quadratic, range, inner_angle, outer_angle, casts_shadows | ✅     | Aimed by rotation; `LookAt` not compared                                             |
| `DirectionalLight` | direction(vec3), color(Rgba), intensity, casts_shadows, shadow_distance                               | ✅     |                                                                                      |
| `Material`         | color(Rgba), cast_shadow, unlit, double_sided, alpha_cutoff, metallic, roughness, normal_scale, occlusion_strength, emissive(Rgba), emissive_strength | ✅     | Tested standalone; RenderWith relationship not compared                              |
| `UseMesh`          | path (target AssetPath)                                                                                                   | ✅     | pair to a mesh Asset, serialized as its AssetPath; script uses `SetMesh`             |
| `Albedo`           | path (target AssetPath)                                                                                                   | ✅     | pair to a texture Asset, serialized as its AssetPath; standalone                     |
| `NormalMap`, `OrmMap`, `EmissiveMap` | path (target AssetPath)                                                                                 | ✅     | as `Albedo`, on the same entity (TestAlbedo)                                         |
| `SpriteAtlas`      | texture_path(string), image_width_px(int), image_height_px(int)                                                           | ✅     | Atlas entity carries SpriteAtlas, Albedo pair and Material                           |
| `UseFont`          | path (target AssetPath)                                                                                                   | ✅     | pair to a font Asset, serialized as its AssetPath; script uses `SetFont`             |
| `UseShader`        | path (target AssetPath)                                                                                                   | ✅     | pair to a Surface Shader Asset, serialized as its AssetPath; script uses `SetSurfaceShader` |
| `SurfaceInputs`    | flags(vector<string>), params(vector<SurfaceParam{name, value(vec4)}>)                                                    | ✅     | a material's surface shader flags and params, checked against the fixture shader's `shaders.json`; script uses `SetSurfaceFlag` / `SetSurfaceParam`|
| `SurfaceRole::<name>`| path (target AssetPath)                                                                                                   | ✅     | runtime Asset Role per own texture (`assets::SurfaceTextureRole`), serialized by its name (`noise`); script uses `SetSurfaceTexture`|
| `Environment`      | sky(Rgba), horizon(Rgba), ground(Rgba), intensity, rotation, draw_background, image (its `EnvironmentImage`'s path)       | 🔧     | **World singleton**, not per-entity — needs `SerializeSingletons()` helper; loading is tested in `post_process_test` |
| `PostProcess`      | exposure(float), tone_desaturation(float), bloom(float)                                                                   | 🔧     | **World singleton**, not per-entity, as `Environment`; loading is tested in `post_process_test` |
| `Translucent`      | (tag)                                                                                                                     | 🔧     | Tag (`"translucent": {}`); not in the fixture yet, tags compare by presence          |
| `Hidden`           | (tag)                                                                                                                     | ✅     | Tag (`"hidden": {}`, `SetHidden`); compared by presence                              |
| `RenderWith`       | (relationship)                                                                                                            | 🚫     | Relationship, not a data component                                                   |
| `UseSpriteAtlas`   | (relationship)                                                                                                            | 🚫     | Relationship, not a data component                                                   |
| `FollowTarget`     | (relationship)                                                                                                            | 🚫     | Relationship, not a data component                                                   |
| `LookAt`           | (relationship)                                                                                                            | 🚫     | Relationship, not a data component                                                   |

---

## animation

| Component              | Meta fields                                                 | Status | Notes                                                                    |
|------------------------|-------------------------------------------------------------|--------|--------------------------------------------------------------------------|
| `UseAnimationSet`      | path (target AssetPath)                                     | ✅     | pair to an animation-set Asset, serialized as its AssetPath              |
| `AnimationPlayer`      | clip, clip_index, clip_duration, time, speed, loop, playing | ✅     | authored in all three paths; a headless world never binds it             |

---

## physics

| Component                 | Meta fields                                             | Status | Notes                                                                 |
|---------------------------|---------------------------------------------------------|--------|-----------------------------------------------------------------------|
| `RigidBody`               | motion_type(enum), mass, linear_damping, angular_damping, friction, restitution, enable_ccd, use_gravity, gravity_scale, layer(enum), collision_mask | ✅     | Scripts name the enums with `Motion_*` / `Layer_*`; a game layer's name joins the `layer` enum when registered |
| `CollisionShape`          | type(enum), offset(vec3), mesh_path(string)             | ✅     | Partial — box_half_extents etc. not in meta; mesh_path only stored    |
| `PhysicsVelocity`         | linear(vec3), angular(vec3)                             | ✅     |                                                                       |
| `CharacterBody`           | max_slope_deg, step_height, stick_to_floor, mass, layer(enum), collision_mask, inner_body | ✅     |                                                       |
| `Gravity`                 | acceleration(vec3)                                      | ✅     |                                                                       |
| `CharacterMove`           | velocity(vec3)                                          | 🚫     | Runtime input; the game writes it every frame                         |
| `CharacterState`          | grounded, ground_entity, ground_normal, velocity        | 🚫     | Derived each frame by the physics module; excluded from diff           |
| `PhysicsForce`            | force(vec3), torque(vec3), clear_after_apply            | 🚫     | One-frame transient; consumed and removed each tick                   |
| `PhysicsImpulse`          | impulse(vec3), point(vec3)                              | 🚫     | Transient; consumed and removed each tick                             |
| `PhysicsVelocityOverride` | linear(vec3), angular(vec3)                             | 🚫     | Transient; consumed and removed each tick                             |
| `CollisionEvents`         | (none registered)                                       | 🚫     | Runtime per-entity collision list; populated by JoltModule each frame |
| `IsTrigger`               | (tag)                                                   | 🚫     | Gameplay flag applied by game code; no data to author                 |
| `IsSleeping`              | (tag)                                                   | 🚫     | Runtime Jolt state; set/cleared by physics backend                    |
| `CollisionLayers`         | (not reflected; names by index)                         | 🚫     | World singleton registry; the level's `collision_layers` list feeds it. Covered by `collision_layers_test` |

---

## timer

| Component  | Meta fields                                           | Status | Notes                     |
|------------|-------------------------------------------------------|--------|---------------------------|
| `Timer`    | remaining, duration, repeat, expired                  | ✅     |                           |
| `Cooldown` | remaining, duration, progress                         | ✅     |                           |
| `Tween`    | elapsed, duration, from, to, easing(int), value, done | ✅     | EasingType exposed as int |

---

## fixed_step

| Component         | Meta fields                       | Status | Notes                                                       |
|-------------------|-----------------------------------|--------|-------------------------------------------------------------|
| `FixedStepConfig` | tick_rate, max_catch_up_ticks, run_while_paused | 🚫     | World singleton set from C++; no level loader               |
| `FixedStepState`  | tick, accumulator, alpha          | 🚫     | Runtime singleton written by the fixed step; not authored   |

---

## particles

| Component         | Meta fields                                                                                                                | Status | Notes                      |
|-------------------|----------------------------------------------------------------------------------------------------------------------------|--------|----------------------------|
| `ParticleEmitter` | rate, accumulator, particleLifetime, speed, startSize, spread, direction(vec3), colorStart(Rgba), colorEnd(Rgba), emitting | ✅     |                            |
| `Particle`        | velocity(vec3), age, lifetime, startSize, colorStart(Rgba), colorEnd(Rgba)                                                 | 🚫     | Runtime per-particle state |

---

## audio

| Component     | Meta fields                                 | Status | Notes                                                                        |
|---------------|---------------------------------------------|--------|------------------------------------------------------------------------------|
| `SoundEffect` | playing(bool), min_gap, pitch_spread        | ✅     |                                                                              |
| `Music`       | loop(bool), volume, playing(bool)           | ✅     |                                                                              |
| `UseSound`    | path (target AssetPath)                     | ✅     | pair to a sound Asset, serialized as its AssetPath; script uses `SetSound`   |
| `UseMusic`    | path (target AssetPath)                     | ✅     | pair to a music Asset, serialized as its AssetPath; script uses `SetMusicTrack` |

---

## graph

| Component         | Meta fields                | Status | Notes                                                                |
|-------------------|----------------------------|--------|----------------------------------------------------------------------|
| `GraphNode`       | label(string), order(int)  | ✅     | Fixed from sequential → pointer-to-member offset in graph_module.cpp |
| `GraphEdgeWeight` | weight(float), tag(string) | ✅     | Fixed from sequential → pointer-to-member offset in graph_module.cpp |
| `NodeId`          | (value type)               | 🚫     | Scalar wrapper; not used as a standalone entity component in tests   |

---

## core

| Component        | Meta fields                                                                 | Status | Notes                                                                        |
|------------------|-----------------------------------------------------------------------------|--------|------------------------------------------------------------------------------|
| `Blackboard`     | (none registered)                                                           | 🚫     | `floats`/`bools`/`strings` maps are not meta-reflected; serializes as `null` |

---

## ai

| Component        | Meta fields                                                                 | Status | Notes                                                                        |
|------------------|-----------------------------------------------------------------------------|--------|------------------------------------------------------------------------------|
| `BehaviorTree`   | tick_interval, tick_timer                                                   | ✅     | Fixed from sequential → pointer-to-member offset in bt_module.cpp            |
| `FSMAgent`       | current_state(string), previous_state(string), state_elapsed, state_changed | ✅     | Fixed from sequential → pointer-to-member offset in fsm_module.cpp           |
| `GOAPAgent`      | needs_replan, plan_failed                                                   | ✅     | Fixed from sequential → pointer-to-member offset in goap_module.cpp          |
| `SteeringAgent`  | max_speed, max_force, mass                                                  | ✅     | Fixed from sequential → pointer-to-member offset in steering_module.cpp      |
| `SteeringTarget` | position(vec3)                                                              | ✅     | Fixed from sequential → pointer-to-member offset in steering_module.cpp      |
| `UtilityAgent`   | current_action(string)                                                      | ✅     | Fixed from sequential → pointer-to-member offset in utility_module.cpp       |

---

## tilemap

| Component           | Meta fields                                                                                                           | Status | Notes                                                                                 |
|---------------------|-----------------------------------------------------------------------------------------------------------------------|--------|---------------------------------------------------------------------------------------|
| `GridPosition`      | x(int), z(int)                                                                                                        | ✅     |                                                                                       |
| `Tilemap`           | width(int), height(int), tile_size_px(int), pixels_per_world_unit(float), tile_ids(array)                             | 🔧     | Can create entity in all 3 paths but properties not fully exposed to AngelScript      |
| `TilemapSpec`       | width(int), height(int), tile_size_px(int), pixels_per_world_unit(float), fill_id(int), fill_name(string), ops(array) | 🔧     | Instruction set for building Tilemap; needs array meta for TilemapOp                  |
| `TileSet`           | tiles(map), name_to_id(map)                                                                                           | 🔧     | Can create empty registry entity in all 3 paths but fields not exposed to AngelScript |
| `TilemapViewport`   | buffer_width(int), buffer_height(int), origin_tile_x(int), origin_tile_z(int)                                         | ✅     | Optional viewport streaming configuration; tested in JSON/C++                         |
| `TileCallbackState` | current_tile_x(int), current_tile_z(int)                                                                              | 🚫     | Runtime state; set by the tilemap system, not authored                                |
| `TileDescriptor`    | id(int), name(string), color(vec4), tex_coords(Rect), walkable(bool)                                                  | 🚫     | A registry entry, not a per-entity component; part of TileSet                         |
| `TilemapMesh`       | mesh(entity)                                                                                                          | 🚫     | Runtime: the baked mesh Asset; set by the mesh builder, not authored                 |

---

## ui

`UIModule` is imported by `EngineContext`, so UI components are registered in every test world. The seventeen
script-registered components below are authored in all three paths (`TestUIPanel`/`TestUIButton`/
`TestUIProgressBar`/`TestUISpinner`/`TestUIImage`/`TestUIStack`/`TestUIAnchor`/`TestUIScrollRect`/`TestUIModal`/`TestUILabel`/
`TestUISlider`/`TestUICheckbox`/`TestUIRadio`/`TestUITextInput`/`TestUITextArea`/`TestUIDropdown`). Runtime
fields (`hovered`/`pressed`/`clicked`/`phase`/`scroll`/`content_size`/`dragging_*`/`caret_blink`/`hover_index`) are
left at defaults — no path runs systems, so they match. Each widget's unreflected members (`std::function`
callbacks, `Dropdown.options` vector) are automatically skipped by the script and JSON layers, so only the
reflected fields are compared.

| Component     | Meta fields                                                                                                                                     | Status | Notes                                                           |
|---------------|-------------------------------------------------------------------------------------------------------------------------------------------------|--------|-----------------------------------------------------------------|
| `UIRect`      | rect(Rect)                                                                                                                                      | ✅     | `core::Rect` value type; set via `.rect.x` etc. in AS           |
| `UIElement`   | z_index(int), visible(bool)                                                                                                                     | ✅     |                                                                 |
| `Panel`       | color(Rgba), border_color(Rgba), border_thickness, roundness, nine_slice(NineSlice)                                                                                 | ✅     | texture is the `PanelTexture` pair (row below)                  |
| `Button`      | label(string), font_size, normal/hover/pressed/border/text colors(Rgba), roundness, nine_slice(NineSlice), icon(Image), icon_placement, hovered, pressed, clicked       | ✅     | `hovered`/`pressed`/`clicked` runtime; default-match            |
| `ProgressBar` | value, min, max, fill_color/track_color/border_color(Rgba), border_thickness, roundness, nine_slice(NineSlice)                                                      | ✅     |                                                                 |
| `Spinner`     | color(Rgba), radius, dot_radius, dots(int), speed, phase                                                                                        | ✅     | `phase` runtime; default-match (no systems run)                 |
| `Image`       | fit(FitMode), source(Rect), tint(Rgba), fill(float), fill_mode(FillMode), overlay_color(Rgba)                                                                                            | ✅     | texture is the `ImageTexture` pair (row below); `fit` via `FitMode_*` |
| `ImageTexture` | path (target AssetPath)                                                                                                                       | ✅     | pair to a texture Asset, serialized as its AssetPath; script uses `SetImageTexture` |
| `PanelTexture` | path (target AssetPath)                                                                                                                       | ✅     | on `TestUIPanel`; JSON `"panel": {"texture": ...}`, script `SetPanelTexture` |
| `ButtonTexture` | path (target AssetPath)                                                                                                                      | ✅     | on `TestUIButton`; JSON `"button": {"texture": ...}`, script `SetButtonTexture` |
| `ButtonIcon`  | path (target AssetPath)                                                                                                                         | ✅     | on `TestUIButton`; JSON `"button": {"icon": {"texture": ...}}`, script `SetButtonIcon` |
| `Stack`       | direction(StackDirection), spacing, padding, stretch                                                                                            | ✅     | Scripts name `direction` with `StackDirection_*`                |
| `UIAnchor`    | anchor(vec2), pivot(vec2), offset(vec2)                                                                                                         | ✅     | `pivot` default -1 (= anchor)                                   |
| `ScrollRect`  | scroll(vec2), content_size(vec2), vertical, horizontal, scrollbar_thickness, wheel_speed, track_color/thumb_color(Rgba), dragging_v, dragging_h | ✅     | `scroll`/`content_size`/`dragging_*` runtime; default-match     |
| `Modal`       | open(bool), backdrop_color(Rgba), close_on_backdrop                                                                                             | ✅     |                                                                 |
| `Label`       | text(string), font_size, color(Rgba), align(TextAlign)                                                                                          | ✅     | Scripts name `align` with `TextAlign_*`                         |
| `Slider`      | value, min, max, step, hovered, dragging                                                                                                        | ✅     | `std::function on_change` skipped; `hovered`/`dragging` runtime |
| `Checkbox`    | checked, label(string), font_size, box_size, colors(Rgba), roundness, hovered                                                                   | ✅     | `std::function on_change` skipped; colors left default          |
| `Radio`       | group(string), value(string), selected, label(string), font_size, radius, colors(Rgba), hovered                                                 | ✅     | `std::function on_change` skipped; colors left default          |
| `TextInput`   | text(string), placeholder(string), max_length, font_size, colors(Rgba), roundness, hovered, caret_blink                                         | ✅     | `std::function` callbacks skipped; `caret_blink` runtime        |
| `TextArea`    | text(string), placeholder(string), max_length, font_size, line_spacing, colors(Rgba), roundness, hovered, caret_blink                           | ✅     | `std::function on_change` skipped; `caret_blink` runtime        |
| `Dropdown`    | selected(int), placeholder(string), open, font_size, row_height, colors(Rgba), roundness, hovered, hover_index                                  | ✅     | `options`(vector) + `std::function` skipped; not compared       |
| `DataBinding` | (std::function + entity handles)                                                                                                                | 🚫     | Binding wiring (callbacks/entity refs); not author-compared     |
| `UIFocus`     | (singleton; flecs::entity)                                                                                                                      | 🚫     | Runtime keyboard-focus handle; not authored                     |

---

## save *(not covered)*

| Component             | Meta fields         | Status | Notes                                           |
|-----------------------|---------------------|--------|-------------------------------------------------|
| `SaveField`           | (function pointers) | 🚫     | Contains `std::function`; not meta-serializable |
| `EntityMemberBinding` | (function pointers) | 🚫     | Contains `std::function`                        |
| `EntitySaveType`      | (function pointers) | 🚫     | Contains `std::function`                        |

---

## input *(not covered)*

| Component    | Meta fields                    | Status | Notes                                         |
|--------------|--------------------------------|--------|-----------------------------------------------|
| `InputState` | (complex keyboard/mouse state) | 🚫     | Runtime; `InputPoll` fills it each frame       |
| `InputSample` | (the window's poll)           | 🚫     | Runtime; filled by the window's poll each frame |
| `CursorLock` | wanted                         | 🚫     | Runtime request, set by game code or a script |

---

## window *(not covered)*

| Component                                          | Meta fields | Status | Notes                                         |
|----------------------------------------------------|-------------|--------|-----------------------------------------------|
| `FrameClock`, `Canvas`, `AssetRoot`, `WindowState` | all         | 🚫     | Runtime; filled from the Window               |
| `WindowSettings`, `QuitRequest`                    | all         | 🚫     | Runtime request, set by game code or a script |

---

## pathfinding

| Component        | Meta fields                             | Status | Notes                                                                  |
|------------------|-----------------------------------------|--------|------------------------------------------------------------------------|
| `PathRequest`    | goal(vec3), algorithm(string)           | 🚫     | Transient; consumed and removed by PathRequestSystem each frame        |
| `PathAgent`      | arrival_radius(float)                   | ✅     | waypoints/current_waypoint/reached_goal are runtime state              |
| `PathFollow`     | mode(PathFollowMode), speed(float)      | ✅     | desired_velocity is runtime output; scripts use `PathFollowMode_*`     |
| `PathAutoReplan` | goal(vec3), algorithm(string), interval | ✅     | timer is runtime state                                                 |
| `PathFollowMode` | SteeringTarget/Kinematic/Direct (enum)  | 🚫     | Enum constants; no per-entity component                                |

---

## Known Bugs

*(None currently known.)*

---

## Adding a New Module to the Test

When you add a new engine module via the `create-module` skill:

1. Add the module's registry name to `ImportOptionalModules` in `main.cpp`.
2. For each **authored** component with meta-registered fields:

- Add a `TestYourComponent` entity in `BuildCppWorld()`.
- Add the equivalent JSON entity to `kTestSceneJson` in `scene_data.hpp`.
- Add the equivalent AngelScript entity setup to `kTestSceneScript` in `scene_data.hpp`.

3. **Use pointer-to-member syntax** for all `.member()` calls when the component has any struct fields that are NOT
   registered:
   ```cpp
   // CORRECT — safe even if unregistered fields precede the registered ones
   world.component<MyComp>()
       .member(&MyComp::field_a, "field_a")
       .member(&MyComp::field_b, "field_b");

   // WRONG — sequential offset tracking breaks when earlier fields are skipped
   world.component<MyComp>()
       .member<float>("field_a")   // assumes field_a is at offset 0
       .member<float>("field_b");
   ```
4. Update this file.
5. Run `scene_equivalence_test` — it must exit 0 with 0 mismatches.
