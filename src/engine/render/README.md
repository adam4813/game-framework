# Render System

Data-driven 3D rendering for Flecs ECS. An entity is drawn by combining an
`ecs::WorldTransform` with a shape component and a `RenderWith` relationship pointing to a **material entity**; the
render systems resolve the world matrix and material, then issue draw calls through the `platform::Platform` interface
(never Raylib directly).

## Relationships and Material Entities

Each renderable entity links to a named **material entity** via the `(RenderWith, mat_entity)` relationship. The
material entity carries all surface data: `Material` (colour, wireframe, cast-shadow, unlit and double-sided flags and
the alpha cutoff; wireframe is desktop-only, since WebGL has no polygon wire mode), optionally an `Albedo` pair
to a texture Asset (diffuse texture), and optionally a `UseShader` pair to its Surface Shader (data only for now). This mirrors AAA engine conventions where
materials own their texture references and multiple objects can share the same material entity.

Materials can be authored declaratively in JSON levels as nested children with a `"link": "render_with"`:

```json
{
  "name": "Floor",
  "components": {
    "transform": {"position": [0, 0, 0]},
    "cube": {"size": [1.0, 1.0, 1.0]}
  },
  "children": [
    {
      "link": "render_with",
      "components": {
        "material": {"color": [235, 240, 235, 255], "cast_shadow": false},
        "albedo": {"path": "textures/checker.png"}
      }
    }
  ]
}
```

The `link: "render_with"` tells the level loader to wire the parent→child relationship. The render module's
`LinkLoader` registers the factory that does this.

In C++, the same pattern:

```cpp
// Create a named material (child of the scene root for auto-cleanup)
auto mat = world.entity("Material::Floor")
    .child_of(sceneRoot)
    .set<render::Material>({.color = {235, 240, 235, 255}, .cast_shadow = false})
    .add<render::Albedo>(assets::LoadTexture(world, assets::ResolveAsset(world, "textures/checker.png")));

// Declare what the object renders with
floor.set<render::CubePrimitive>({.size = {1.0F, 1.0F, 1.0F}})
     .add<render::RenderWith>(mat);
```

`RenderWith` is registered with `flecs::Exclusive` so each entity can target at most one material. The `.self().up()`
flags on the render system query also match entities whose ChildOf ancestor has `RenderWith`, enabling parent-inherited
materials.

### ScriptTraversal — transparent script access

`Material` is tagged with `(ScriptTraversal, RenderWith)` on its component entity.
This tells the scripting backend to navigate through `RenderWith` when `GetMaterial()` etc. are
called from a script and the component is not found directly on the host entity — allowing scripts to work without any
code changes regardless of where the material data lives. The albedo is a pair, not a component, so scripts reach it
through `GetAlbedo(entity)` / `SetAlbedo(entity, path)`, which resolve the material the same way (`MaterialSourceOf`).

## Camera and LookAt Relationship

A camera entity carries an `ecs::Transform` (for position/rotation) and an optional `(LookAt, target_entity)`
relationship.

- If `LookAt` is set, `Render3DBegin` aims the camera at the target entity's `WorldTransform.position`.
- If not set, the camera looks forward along its own rotation.

Matrices are computed **on-demand** each frame in `Render3DBegin` from the camera's `WorldTransform` and its `LookAt`
target. There is no `CameraTransformUpdate` observer caching old values — the physics debug renderer always reads fresh
matrices.

Declare a camera with a target in JSON via the `refs` field:

```json
{
  "name": "Camera",
  "components": {
    "transform": {"position": [0.0, 5.0, 5.0]},
    "camera": {"fov": 60.0, "aspect_ratio": 1.7777778}
  },
  "refs": {
    "look_at": "CameraTarget"
  }
}
```

The level loader resolves `"look_at": "CameraTarget"` in a second pass and wires `LookAt(camera → CameraTarget)` once
all named entities are built.

## Follow camera

`CameraFollow` plus a `(FollowTarget, target)` relationship make a camera track any entity (no tag query). The
`CameraFollowUpdate` system (PreStore, after `TransformPropagation`, `GameScene`, `Pausable`) sets the camera's
`Transform.position` to the target's `WorldTransform.position + offset` and recomposes the camera's `WorldTransform`, so
`Render3DBegin` sees this frame's target position (no one-frame lag).

| Field | Meaning |
|---|---|
| `offset` | World-space offset from the target. |
| `smoothing` | Exponential time constant in seconds; 0 lands on the exact offset. The camera closes `1 - exp(-dt / smoothing)` of the gap each frame, so it converges in the same time at any frame rate. |
| `use_bounds`, `bounds_min`, `bounds_max` | When `use_bounds` is set, the camera position is clamped to this box. |

A camera with no target (or a target without a `WorldTransform`) stays still. Only the position is written, in world
space, so keep a following camera unparented. Aim still comes from `LookAt` or the camera's own rotation. Level JSON:

```json
{
  "name": "Camera",
  "components": {
    "transform": {},
    "camera": {},
    "camera_follow": {"offset": [0, 8, 10], "smoothing": 0.15, "bounds": {"min": [-20, 2, -20], "max": [20, 20, 20]}}
  },
  "refs": {"follow_target": "Player", "look_at": "Player"}
}
```

`bounds` is optional. Look-ahead, shake and camera blending are not part of this component.

## Lighting, Shadows, and Textures

Primitives are drawn as **lit meshes** through a Phong shader (`assets/shaders/lit.*`), the same source on desktop and
the web (see "Shaders" below).

- **Phong shading** — ambient + one directional light + specular, configured from `AmbientLight` and `DirectionalLight`.
- **Point lights** — a `point_light` entity (`PointLight { color, intensity, constant, linear, quadratic, range }`, all
  optional in level JSON) lights primitives, models (skinned ones too), instanced batches and translucent draws from its
  `WorldTransform` position, on top of the ambient and directional terms. Any number; see "Many point lights" below.
  Point lights cast no shadows.
- **Loaded models** — a `mesh` entity queues one `RenderCommand` holding its model handle, and `Render3DFlush` draws
  all copies of a model that share a texture and material flags in one instanced draw per sub-mesh (plus one for
  shadows). Tint is per instance, so differently colored copies still batch. Sub-meshes keep their authored texture,
  color, vertex colors and double-sided flag. Models with `wireframe` draw directly, one call per
  sub-mesh, before the batch.
- **Model culling** — a static opaque model outside the camera frustum isn't drawn, and neither is its shadow (the
  primitives' rule). `Platform::MeshBounds` gives its bounding sphere, computed at load; an entity's own
  `FrustumCullRadius` replaces it, so a large one keeps an off-screen caster's shadow.
- **Models are Assets** — `"mesh": {"path": ...}` points the entity's `UseMesh` Asset Role at the mesh Asset for that
  file (`assets::LoadMesh`, ADR 0012), which holds the model's local bounds (`MeshBounds`) read on the CPU, so a
  headless world knows them. Every entity naming the path shares the Asset, which is destroyed with its last user, and
  a prefab's pair is inherited by its instances. Until the Renderer exists, `SyncMeshCache` (PreStore) loads each mesh
  Asset's model through `Platform::LoadMesh` by its path once and unloads it when the Asset is gone (`MeshCache`);
  `SyncAnimationSetCache` does the same for animation-set Assets, and `SyncFontCache` for font Assets with a file
  (`Platform::LoadFont`, `FontCache`), which the UI flush draws text with.
- **Skinned models** — a `mesh` entity that also has a `skeletal_animation_set` (`UseAnimationSet`) is drawn by
  `RenderSkinnedMeshes`
  (and skipped by `RenderMeshes`) through `Platform::DrawSkinnedMesh`, at its `AnimationPlayer`'s clip and time (clip 0
  at time 0 without a player). See `src/engine/animation/README.md`.
- **Shadows** — cheap **planar projected shadows** flattened onto `DirectionalLight.shadow_ground_y`. No render targets,
  so it works on desktop and WebGL alike.
- **Unlit** — `Material.unlit` draws the colour exactly as given, skipping the scene light (flat white art, markers,
  tilemaps and sprite sheets). It is independent of `cast_shadow`, which only controls the projected shadow.
- **Alpha cutoff** — `Material.alpha_cutoff` (`"alpha_cutoff": 0.5` in a level's `material`) alpha-tests after glTF's
  MASK mode: above 0, a texel whose texture alpha is below the cutoff isn't drawn, and its projected shadow keeps the
  same holes. 0, the default, is off. Unlike glTF, only the texture's alpha is tested, so the color's and the vertex alpha stay
  plain opacity: a `Translucent` cutout fades without losing its silhouette. It combines with `unlit` (sprite sheets)
  or with lighting (leaves). Every draw path honors it, and the instanced batch splits by cutoff.
- **Double-sided** — `Material.double_sided` (`"double_sided": true` in a level's `material`) turns back-face culling
  off for that draw, on every path (primitives, instanced batches, models, skinned models, dynamic meshes). Use it for
  foliage cards, flags and banners, grates, ribbons, and open geometry whose inside shows; billboards and particles
  always face the camera and don't need it. The lit shaders flip a back face's normal (`gl_FrontFacing`), so each side
  is lit by the lights on its own side. The planar shadow pass stays culled. A model's glTF `materials[].doubleSided`
  (Blender: material **Backface Culling** off) makes the meshes using that material double-sided, read with cgltf at
  load since raylib's loader drops it. The flags combine: `true` on the entity's `Material` makes the whole model
  double-sided, but `false` can't turn off an asset's flag; fix that in the asset. Alpha-cutout surfaces are fine;
  **blended** double-sided surfaces draw their two faces in no fixed order and can show sorting artifacts. Desktop and
  WebGL alike. Sandbox example: `DoubleSidedSign` beside a culled `SingleSidedSign` in `games/sandbox/assets/levels/demo.level.json`.
- **Textures** — a material points at texture Assets (ADR 0012, `engine/assets/README.md`) through the Asset Roles
  `Albedo`, `NormalMap`, `OrmMap` and `EmissiveMap`: exclusive pairs, so `e.add<Albedo>(other)` swaps the texture.
  Each pair counts as one user of its texture, which is destroyed with its last user. A prefab's pairs are inherited by
  its instances, and a renderable reaches its material entity's through `RenderWith`. Only `Albedo` is drawn today.
  `UseShader` points a material at its Surface Shader (ADR 0013), a shader Asset for one file
  (`assets::LoadSurfaceShader(world, path)`; level JSON `"shader": {"path": "shaders/x.wgsl"}`). It is data only for
  now: the raylib backend draws every material with its built-in lit shaders, picked by the `Material` fields, so a
  level never names an engine GLSL file.
- **Texture upload** — until the Renderer exists, the `SyncTextureCache` system (PreStore) is the drawing side's GPU
  copy (`TextureCache`): it uploads an image Asset it hasn't seen with its `ImageData::sampler`, rewrites one whose
  `ImageData::version` moved (afresh when the size or sampler changed), and frees the GPU texture of an Asset that is
  gone. A file texture's sampler is mipmapped and bilinear, a runtime image's nearest unless its maker says otherwise.
- **Runtime textures** — `assets::CreateImage(world, w, h, rgba, sampler)` makes an image Asset with no path, so a lit
  mesh can show a texture the game makes (`e.add<Albedo>(image)`) and keeps changing with `assets::UpdateImage`. The
  game owns it: removing the pair frees nothing, so `destruct()` it yourself. Sandbox example: the
  `RuntimeAlbedoQuad` in `CubeScene` (`games/sandbox/src/game/cube_scene.cpp`).
- **Runtime meshes** — `assets::CreateMesh(world, {positions, indices, colors, uvs})` makes a mesh Asset with no path;
  `e.add<UseMesh>(mesh)` draws it (`RenderDynamicMeshes`, or the translucent pass), lit, textured by the material's
  albedo and tinted by its vertex colors. `assets::UpdateMeshUVs` / `UpdateMeshColors` change it; positions and indices
  are fixed. Until the Renderer exists, `SyncDynamicMeshCache` (PreStore) uploads it through
  `Platform::UploadDynamicMesh`, rewrites its colors and UVs when its version moves, and frees it the Frame after the
  Asset goes (`DynamicMeshCache`). The maker destroys it. Examples: a tilemap's baked grid, `TranslucentScene`'s wall.

## Many point lights

Point lights are drawn with clustered forward shading (ADR 0009): a scene can author any number, and a fragment pays
only for the lights that reach its part of the view. Lights outside the camera's view cost nothing on the GPU.

**Give a light a `range`.** Attenuation, `1 / (constant + linear·d + quadratic·d²)`, never reaches zero by itself, so the
light also falls off smoothly to zero at `range` world units. A small range is what keeps many lights cheap. Left at 0
(the default), the range is derived as the distance where attenuation times intensity falls to 1/256: about 88 m for
the default terms, and never more than 1000 m (`EffectiveRange`, `point_light_range.hpp`).

```json
{
  "name": "Lamp",
  "components": {
    "transform": {"position": [2.0, 3.0, 0.0]},
    "point_light": {"color": [255, 180, 120, 255], "intensity": 1.5, "range": 6.0}
  }
}
```

**Budgets** (`engine/platform/light_clusters.hpp`) apply to what is in view, not to what is authored: 512 visible lights
per Frame (`kMaxVisibleLights`) and 64 per cluster (`kMaxLightsPerCluster`). Over either, the most important lights are
kept, by intensity over squared distance to the camera, with ties broken by entity id so a still view doesn't flicker.
Each budget logs a warning the first time it is exceeded. A cluster over its budget drops lights its neighbors may keep,
so a seam can show along a tile's edge: use smaller ranges there.

**How it works.** Each Frame `RenderLightingUpload` hands every `PointLight` to `Platform::SetLighting`. The backend calls
`BuildLightClusters`, which culls the lights to the camera and lists them per cluster: 16 x 9 screen tiles by 24 depth
slices, exponential in depth from 2 m to 250 m, with the first and last slices covering everything nearer and farther.
The lights, the cluster ranges and the light indices go up as three RGBA32F textures, on texture units 12 to 14 (raylib
binds material maps to 0 to 11), and `lighting.glsl` reads them with `texelFetch`.

**Cost.** `RenderStats` and the `render.lights.*` profiler plots hold the light counts, the dropped counts and the CPU
time of the cluster build. Frame times of the sandbox's Many Lights scene at 1280x720, measured 2026-11-23:

| Lights in view | Desktop (RTX 3080 Ti, uncapped) | Web (SwiftShader, so all on the CPU) |
|---|---|---|
| 4 | 0.55-0.71 ms | 36.4 ms |
| 64 | 0.57-0.74 ms | 43.9 ms |
| 256 | 0.65-0.82 ms | 73.7 ms |
| 512 | 0.76-0.95 ms | 113.4 ms |
| 256, plus 2000 out of view | 0.69-0.85 ms | 74.0 ms |

The desktop column is the whole Frame over two runs, which differ by about 0.15 ms; within a run the 2000 lights out of
view add 0.02 to 0.04 ms of CPU (culling them and their markers). The web build in a GPU-backed browser on the same
machine holds the page's 16.7 ms at every count. The cluster build takes about 0.1 ms for 256 lights and 0.2 to 0.3 ms
for 512.

Sandbox example: `LightsScene` (`games/sandbox/src/game/lights_scene.cpp`,
`games/sandbox/assets/levels/lights_demo.level.json`).

## Shaders

A shader file serves desktop (GLSL 330) and the web (GLSL 300 es) alike: the backend prepends the target's `#version`
and precision lines, so the file has neither, and expands `#include "file"` lines, found next to the including file
(`engine/platform/shader_source.hpp`). Write what both dialects accept: `in`/`out`, `texture`, float literals with a
decimal point. `#ifdef GL_ES` separates them where it must. A file that starts with its own `#version` is compiled as it
is.

The built-in lit shaders get the scene lighting by including `lighting.glsl` and calling
`SceneLighting(worldPosition, normal)`; the backend feeds its uniforms. `lit.vs` supplies `fragPosition` and
`fragNormal`:

```glsl
#include "lighting.glsl"
in vec3 fragPosition;
in vec3 fragNormal;
out vec4 finalColor;
void main() {
	finalColor = vec4(SceneLighting(fragPosition, normalize(fragNormal)), 1.0);
}
```

## 3D lines

To draw a line between two world points (a link between buildings, a laser, a debug ray), push a `Line3D` onto the
`LineQueue` singleton from a scene's `Tick`, or from a per-Frame, single-threaded system that runs before `OnStore`.
Not from a FixedStep system: a Frame runs zero or several Ticks, so its line would flicker or draw twice. Not from a
`multi_threaded` system: the push is unsynchronized. Scripts call `DrawLine3D(from, to, color)`, which pushes for
them (`docs/script-api-reference.md`, "Render").

```cpp
world.get_mut<render::LineQueue>().lines.push_back(
    {.from = a.position, .to = b.position, .color = {40, 220, 255, 255}});
```

`Render3DLines` draws the queue inside the 3D pass through `Platform::DrawLine3D`, depth-tested against the scene, so
geometry in front of a line hides it. It runs before `Render3DFlush` and the lines write depth like opaque geometry,
so a `Translucent` entity in front of a line blends over it. It then clears the queue: a line shows for one frame, so
push it every frame you want it seen. With no camera there's no 3D pass and the queue is cleared undrawn. Lines are
one pixel wide and unlit on desktop and WebGL alike; there's no thickness (`engine/platform/README.md`, "Lines"). Sandbox example: `CubeScene` draws a line behind the falling cube and one that
slopes through the floor (`games/sandbox/src/game/cube_scene.cpp`).

## Translucent pass

Add the `Translucent` tag (`"translucent": {}` in level JSON) to draw an entity see-through, by the alpha of its
`Material.color`. It works on every shape: cube, sphere, quad, capsule, `UseMesh` models (skinned ones too) and
runtime meshes. Use it for placement previews (a translucent copy of a model), glass, ghosts and force fields.

```json
{
  "name": "PlacementPreview",
  "components": {
    "transform": {"position": [2.0, 0.0, 0.0]},
    "mesh": {"path": "models/robot.glb"},
    "material": {"color": [120, 200, 255, 110], "unlit": true},
    "translucent": {}
  }
}
```

A `Translucent` entity skips the opaque passes (the instanced batch, `RenderMeshes`, `RenderSkinnedMeshes`,
`RenderDynamicMeshes`, `RenderCapsules`). `Render3DTranslucent` draws it after all opaque geometry,
alpha-blended, with depth test on and depth write off, so it never hides what draws after it. The pass sorts its
entities back to front by the distance from the camera to each entity's `WorldTransform` position, so overlapping
translucent objects composite in the right order. `Material.unlit` gives the flat color a preview usually wants; a tint
and an albedo work as on the opaque path. Removing the tag returns the entity to the opaque passes.

Limits:

- **Per-object sort, not per-triangle.** Two translucent objects that intersect, or whose centers sort the wrong way
  round (a long object beside a small one), can blend in the wrong order where they overlap. One concave model seen
  through itself can show its far faces over its near ones; a capsule's body and caps blend over each other at the
  seams.
- **No instancing.** Each translucent entity is its own draw call, so keep the count small (tens, not thousands).
- **No frustum cull** except an entity's own `FrustumCullRadius`.
- **Shadows** still draw for a translucent object with `cast_shadow`, as solid as an opaque one's; turn `cast_shadow`
  off for a ghostly preview.

Sandbox example: `TranslucentScene` (`games/sandbox/src/game/translucent_scene.cpp`,
`games/sandbox/assets/levels/translucent_demo.level.json`).

A runtime mesh's vertex alpha is plain opacity in every engine shader.
`TranslucentScene`'s wall is a half-opaque, unlit runtime mesh with an `alpha_cutoff` of 0.5.

## RenderFrame and extraction

Each Frame, the `RenderFrame` singleton (`render_frame.hpp`) holds the whole 3D Frame as plain data (ADR 0010):
`views`, `draws`, `materials`, `skins`, `lights`, `environment`, `assets` and `settings`. It is reused from Frame to
Frame, vectors cleared and capacity kept. This is the expand step: the drawing systems below still draw, and nothing
reads the frame but tests until the Renderer does.

- **Who fills it.** `ClearRenderFrame` is the first `OnStore` system and runs in every scene. Then, in `GameScene`s,
  `ExtractView`, `ExtractLights`, `ExtractCubes` / `Spheres` / `Quads` / `Capsules` and `ExtractMeshes` fill it, and
  `ExtractAssets` lists every live Asset in every scene (menus draw textures and fonts too). None is `Pausable`, so a
  paused world still shows what a non-Pausable system moves. They run on one thread and append in query order.
- **Never culled.** Every drawable entity is in `draws`, seen or not, so a pass with another view (a shadow) still finds
  an off-screen caster. There is no Camera gate: a world with no Camera still extracts its draws, and `views` is empty.
- **`DrawItem`** — `{shape, shape_size, mesh, material, transform, bounds, flags, entity, part, extra}`. A cube,
  sphere, quad or capsule is one item with its own size in `shape_size`, out of the transform. A `UseMesh` model is one
  item per part (`assets::MeshParts`, raylib's mesh order), each bounded by its part; a skinned one has `extra` index
  its `skins` entry (`{animation_set, clip, time}`); a runtime mesh is one item whose version is its `assets` entry's.
  `Translucent` is a flag, as are the Material's `cast_shadow`, `double_sided`, `unlit` and `wireframe`. `bounds` is a
  world-space sphere.
- **Materials** are resolved once per Frame per material entity (a `RenderWith` target, or a parent's), shared by every
  item drawing with it, and once per entity for an inline `Material`. A material entity's textures and Surface Shader
  are its Asset Role targets, inherited through `IsA`. A shape with no material source gets the default `Material`;
  a model with none isn't extracted, nor a skinned one whose animation set has no clips, as the draw systems skip them.
- **Views** — the first `Camera` only, as `View {id, view, proj, projection, viewport, target}`: `id` is the camera
  entity, the projection uses the Canvas aspect, and `target` 0 is the Canvas.
- **Lights** — every `DirectionalLight` and `PointLight`, unsorted and in authored units (a point light's `range` is
  `EffectiveRange`). `environment` is the `AmbientLight`.
- **Assets** — `{id, kind, version, data, path}` for every live Asset; `data` points at its CPU data until the next
  extraction.

## Structure

- **render_frame.hpp** — the `RenderFrame` singleton and the types it holds (`DrawItem`, `RenderMaterial`, `SkinPose`,
  `View`, `RenderLight`, `FrameAsset`).
- **render_extraction.hpp/cpp** — the systems that clear and fill the `RenderFrame`.
- **render_components.hpp** — plain-data components: shape primitives, `Material`, the texture Asset Roles (`Albedo`,
  `NormalMap`, `OrmMap`, `EmissiveMap`), the `UseMesh` and `UseShader` Asset Roles, the `TextureCache`, `MeshCache`,
  `DynamicMeshCache`, `AnimationSetCache` and `FontCache` singletons,
  `RenderWith` (relationship tag), `LookAt` (relationship tag), lights (`AmbientLight`, `DirectionalLight`, `PointLight`),
  `Camera`, and the `Translucent` tag.
- **point_light_range.hpp** — the distance at which a `PointLight` ends.
- **translucent_pass.hpp** — the translucent pass's draw record and its back-to-front sort.
- **render_module.hpp/cpp** — reflection, scripting registration (`ScriptTraversal` tagging), observers, systems.
- **render.hpp** — public umbrella header.

## Primitive Rendering Template

`RegisterPrimitiveEnqueuer<TPrim>(world, name, zone, shape, unit_radius, to_model)` registers the system that queues
shape `TPrim` into the instanced batch: it frustum-culls each entity, reads an inline `Material` and the `Albedo`
pair once per table (a `RenderWith` material entity per entity), and appends a `RenderCommand` for the
built-in mesh `shape`. `Render3DFlush` draws the batch. Models, skinned models and runtime meshes have their own systems
(`RenderMeshes`, `RenderSkinnedMeshes`, `RenderDynamicMeshes`), which find the mesh through the `UseMesh` pair's
target.

## Adding a renderable to an entity

```cpp
auto e = world.entity();
e.set<engine::ecs::WorldTransform>({/* position/rotation/scale + matrix */});

// Pick exactly one shape:
e.set<engine::render::CubePrimitive>({.size = {1.0F, 1.0F, 1.0F}});
// e.set<engine::render::SpherePrimitive>({.radius = 0.5F});
// e.set<engine::render::QuadPrimitive>({.size = {2.0F, 2.0F}});
// e.set<engine::render::CapsulePrimitive>({.radius = 0.5F, .height = 1.0F});
// e.add<engine::render::UseMesh>(engine::assets::LoadMesh(world, dataDir + "/models/ball.glb"));

// Create a material entity (child of scene root for auto-cleanup)
auto mat = world.entity("Material::MyObject")
    .child_of(sceneRoot)
    .set<engine::render::Material>({.color = {200, 120, 60, 255}, .wireframe = false, .cast_shadow = true});

// Optional: diffuse texture and/or surface shader on the material entity
engine::assets::UseTexture<engine::render::Albedo>(mat, dataDir + "/textures/checker.png");
// mat.add<engine::render::UseShader>(engine::assets::LoadSurfaceShader(world, dataDir + "/shaders/water.wgsl"));

// Link the renderable to its material
e.add<engine::render::RenderWith>(mat);
```

The shape component describes the base primitive; the `WorldTransform` matrix is applied on top.

### Many entities, each with its own colour (hordes, tile grids, hit flash)

Put a plain `Material` on each entity instead of a `RenderWith` target. The cube, sphere and quad enqueuers read an
inline `Material` as a table column (the fast path), and the platform still instances every command with the same mesh
into one draw call, because colour is per instance. A unique material entity per renderable puts every entity in its own
table and falls back to a per-entity relationship lookup. To tint one instance (a hit flash), change its `Material.color`
in place.

```cpp
// A crab: a root with a Transform, and child spheres that each carry their own tint.
world.entity().child_of(crab)
    .set<spatial::Transform>({.position = {0.85F, 0.5F, 0.7F}})
    .set<render::SpherePrimitive>({.radius = 0.32F})
    .set<render::Material>({.color = {216, 69, 43, 255}});
```

Working example: `games/crabnado/src/horde.cpp`. `RenderStats` (`queued`, `draw_calls`, `instances`) confirms the
batching at runtime.

