# Render System

Data-driven 3D rendering for Flecs ECS. An entity is drawn by combining an
`ecs::WorldTransform` with a shape component and a `RenderWith` relationship pointing to a **material entity**. The
render module draws nothing itself: each Frame its extraction systems fill the `RenderFrame` with plain data, and App
hands that to the `Renderer` (`renderer.hpp`), the one call that draws (ADR 0010).

The `Renderer` is `WebGpuRenderer` in `webgpu/` (ADR 0011), on desktop and the web alike: "The Renderer" below goes
through its Frame. Its GPU, layouts and shaders come from the gfx layer (`src/engine/gfx/README.md`). `RunApp` wraps it in a `RecoveringRenderer`
(`webgpu/recovering_renderer.hpp`), which makes a new one on a new device when the GPU device is lost; the
`DeviceLossDrill` singleton (`renderer.hpp`) loses it on purpose to try that (gfx README, "Device loss").

## Relationships and Material Entities

Each renderable entity links to a named **material entity** via the `(RenderWith, mat_entity)` relationship. The
material entity carries all surface data: `Material` (color, cast-shadow, unlit and double-sided flags and
the alpha cutoff), optionally an `Albedo` pair
to a texture Asset (diffuse texture), and optionally a `UseShader` pair to its Surface Shader. This mirrors AAA engine conventions where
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
code changes regardless of where the material data lives. The textures and the Surface Shader are Asset Roles, not
components, so scripts reach them through `entity.GetAlbedo()` / `entity.SetAlbedo(path)` and their like, registered with
`MaterialSourceOf`: the lookup the extraction itself uses.

## Camera and LookAt Relationship

A camera entity carries an `ecs::Transform` (for position/rotation) and an optional `(LookAt, target_entity)`
relationship.

- If `LookAt` is set, `ExtractView` aims the camera at the target entity's `WorldTransform.position`.
- If not set, the camera looks forward along its own rotation.

A `SpotLight` is aimed the same way.

Matrices are computed **on-demand** each frame in `ExtractView` from the camera's `WorldTransform` and its `LookAt`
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
`ExtractView` sees this frame's target position (no one-frame lag).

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

Primitives are drawn as **lit meshes** through the standard surface shader (`assets/shaders/wgsl/standard.wgsl`), lit by
`lighting.wgsl`, the same source on desktop and the web (see "Surface shaders" below).

- **Linear light** — every authored color (an `Rgba`, a vertex color, an albedo map) is sRGB-encoded. The Renderer
  converts them to linear light, adds the lights up with no upper limit, and brings the sum to the screen through a
  tone curve ("Exposure and the tone curve" below).
- **Shading** — physically based (GGX, Smith, Schlick) for the one `DirectionalLight` and the point and spot lights, plus the
  `Environment` ("Environment light" below). Direct and indirect light are separate sums (`direct_light()`; `indirect_diffuse()` and
  `indirect_specular()`), and a surface shader's `occlusion` dims the indirect one only. With several
  `DirectionalLight`s, the one with the lowest entity id is used, for shading and for shadows.
- **What an intensity means** — a light of intensity 1 makes a white, rough, non-metal surface facing it show as 1 (white,
  before the tone curve). So the diffuse term is the albedo, **not** divided by pi, and the specular term is
  multiplied by pi to match. In physical units an intensity of 1 is an irradiance of pi. There is no global light scale. A white `Environment` of intensity 1 also shows on a white surface as 1.
- **Materials** — `Material.metallic` (0 by default) and `roughness` (0.6) set how a lit surface reflects;
  `emissive` (a color, black by default) times `emissive_strength` (1) is light it gives off, added to an unlit
  surface too, and brighter than white above a strength of 1. In a level:
  `"material": {"metallic": 1.0, "roughness": 0.3, "emissive": [255, 120, 0, 255], "emissive_strength": 4.0}`.
  Emissive lights nothing around it. A metal scatters no light: away from its highlights it
  shows what it reflects of the `Environment`.
- **Point lights** — a `point_light` entity
  (`PointLight { color, intensity, constant, linear, quadratic, range, casts_shadows }`, all
  optional in level JSON) lights primitives, models (skinned ones too), instanced batches and translucent draws from its
  `WorldTransform` position, on top of the environment and directional terms. Any number; see "Many point lights" below.
  It casts shadows with `casts_shadows` on; see "Point and spot light shadows" below.
- **Spot lights** — a `spot_light` entity (`SpotLight`): a point light that shines only in a cone. See "Spot lights" below.
- **Loaded models** — a `mesh` entity is one `DrawItem` per sub-mesh, and the Renderer draws all copies of a sub-mesh
  that share a texture and material flags in one instanced draw. Tint is per instance, so
  differently colored copies still batch. Sub-meshes keep their authored texture, color, vertex colors and double-sided
  flag.
- **Culling** — the Renderer leaves out an item whose bounds (`DrawItem::bounds`, grown by `kCullMargin`) the view
  can't see. A model sub-mesh's bounds are its part's (`assets::MeshParts`), read on the CPU.
  A posed model's parts are bounded by its posed sphere instead (below).
- **Models are Assets** — `"mesh": {"path": ...}` points the entity's `UseMesh` Asset Role at the mesh Asset for that
  file (`assets::LoadMesh`, ADR 0012), which holds the model's local bounds (`MeshBounds`) read on the CPU, so a
  headless world knows them. Every entity naming the path shares the Asset, which is destroyed with its last user, and
  a prefab's pair is inherited by its instances. The Renderer pulls Assets (ADR 0012): each Frame it diffs
  `RenderFrame::assets` against its GPU cache (`AssetCache`, `asset_cache.hpp`), so it uploads a mesh Asset
  once, and frees it when the Asset leaves the list. Font files load the same way.
- **glTF materials and overrides** — each glTF material of a model file is a material Asset at
  `<file>#material/<name>` (`engine/assets/README.md`), and each part draws with its own under the entity's material
  (`MaterialForPart`, `part_material.hpp`): the entity's `color` multiplies every part's base color; its `Albedo` (and
  other maps) replace every part's; `double_sided` and `unlit` are on when either sets them; `cast_shadow: false` turns
  shadows off for every part; an `alpha_cutoff` above 0 replaces the part's; metallic, roughness, `normal_scale`,
  `occlusion_strength` and emissive always come from the part, so the entity's do nothing on a model. A glTF `BLEND` material makes its parts
  translucent. To change one material of a model, edit its Asset in the level's `"assets"` section; fields left out keep
  the file's values, and the edit shows on every entity drawing that model while its Asset lives, in any scene
  (`engine/level/README.md`, "Editing Assets"):

  ```json
  "assets": {"models/robot.glb#material/Main": {"material": {"color": [90, 160, 255, 255], "unlit": true}}}
  ```

- **Skinned models** — a `mesh` entity whose file has a skin is drawn posed (the item's `skins` entry). With a
  `skeletal_animation_set` (`UseAnimationSet`) and an `AnimationPlayer` it shows the player's clip and time, else its
  rest pose. See `src/engine/animation/README.md`.
- **Poses on the CPU** — every entity drawing a mesh Asset with a skin gets an `animation::SkeletonPose`
  (`AttachSkeletonPoses`), which `PoseSkeletons` (`OnUpdate`, after `AdvanceAnimation`, `GameScene`, not `Pausable`;
  `skeleton_posing.hpp`) samples only when the player's time, clip or animation set changed, or once at rest with no
  bound player. Extraction copies it into the Frame (`SkinPose`, `joint_matrices`) for the Renderer's skinning,
  and bounds every part of the model by the sphere around its posed joints. Unmatched clip joints are logged.
- **Skinning** — before any view, one compute pass (`skinning.wgsl`) writes each posed model's vertices
  (position and normal in model space, 24 bytes a vertex) into its region of one pooled buffer, keyed by the drawn
  entity with its generation and freed when the model leaves the Frame's `skins` (`skin_regions.hpp`). It runs only for
  a model whose `pose_version` moved or whose region is new, whether it's in view or not, so a paused animation costs
  nothing: a Frame with nothing to pose runs no compute pass, and `RenderStats::skins_posed` (the stats panel's "skins
  posed", the `render.skins_posed` plot) stays 0. The mesh's joints, weights and inverse binds upload once with it; the
  Frame's `joint_matrices` are bound only in the compute pass. The model's parts draw from its posed positions and
  normals with the mesh's own uv0 and color0, in the rigid vertex layout. Any joint count. While `skinning.wgsl` still
  compiles (a browser's) the posed parts are left out (`draws_skipped`); if it fails they stand in their bind pose.
  An animated glTF file with no skin gets a generated rigid one at import (`src/engine/assets/README.md`).
- **Shadows** — the directional light casts soft-edged shadows onto every lit surface up to
  `DirectionalLight.shadow_distance` (80 m by default) from the camera; a shorter one is sharper. They are split by
  distance over `RenderSettings.shadow_cascades` shadow maps, sharpest near the camera, which move by whole texels so
  edges don't shimmer as the camera moves or turns (`shadow_views.hpp`, ADR 0014). Whatever has `Material.cast_shadow`
  on casts, seen by the camera or not: a cutout with its holes, a posed model in its pose, a `vertex_offset` where it
  moves the surface, and a `Translucent` item as solidly as an opaque one. Edges blur over about 5 texels of the map,
  the same on every target, so they are softer far away, and neighboring cascades dither into each other in a short
  band. A single-sided surface facing away from the light casts nothing, as it would draw nothing seen from there.
  `DirectionalLight.casts_shadows` turns them off, and the default light of a world with none casts none. A shadow dims
  that light only, never the environment or the other lights.
- **Unlit** — `Material.unlit` draws the color exactly as given, skipping the scene light, the exposure and the tone
  curve (flat white art, markers, tilemaps and sprite sheets). It is independent of `cast_shadow`. Exact means opaque
  and one color: a tint times a texture multiplies as light, and a `Translucent` one blends as light before the tone
  curve, so a see-through white covers more than its alpha suggests.
- **Alpha cutoff** — `Material.alpha_cutoff` (`"alpha_cutoff": 0.5` in a level's `material`) alpha-tests after glTF's
  MASK mode: above 0, a texel whose texture alpha is below the cutoff isn't drawn. 0, the default, is off. Unlike glTF, only the texture's alpha is tested, so the color's and the vertex alpha stay
  plain opacity: a `Translucent` cutout fades without losing its silhouette. It combines with `unlit` (sprite sheets)
  or with lighting (leaves). Every draw path honors it, and the instanced batch splits by cutoff.
- **Double-sided** — `Material.double_sided` (`"double_sided": true` in a level's `material`) turns back-face culling
  off for that draw, on every path (primitives, instanced batches, models, skinned models, runtime meshes). Use it for
  foliage cards, flags and banners, grates, ribbons, and open geometry whose inside shows; billboards and particles
  always face the camera and don't need it. A back face's normal is flipped, so each side
  is lit by the lights on its own side. A model's glTF `materials[].doubleSided`
  (Blender: material **Backface Culling** off) makes the meshes using that material double-sided. The flags combine: `true` on the entity's `Material` makes the whole model
  double-sided, but `false` can't turn off an asset's flag; fix that in the asset. Alpha-cutout surfaces are fine;
  **blended** double-sided surfaces draw their two faces in no fixed order and can show sorting artifacts. Sandbox example: `DoubleSidedSign` beside a culled `SingleSidedSign` in `games/sandbox/assets/levels/demo.level.json`.
- **Textures** — a material points at texture Assets (ADR 0012, `engine/assets/README.md`) through the Asset Roles
  `Albedo`, `NormalMap`, `OrmMap` and `EmissiveMap`: exclusive pairs, so `e.add<Albedo>(other)` swaps the texture.
  Each pair counts as one user of its texture, which is destroyed with its last user. A prefab's pairs are inherited by
  its instances, and a renderable reaches its material entity's through `RenderWith`.
  Level JSON names them `"albedo"`, `"normal_map"`, `"orm_map"` and `"emissive_map"`, each `{"path": ...}`, beside
  `"material"`. The standard surface multiplies each map by the material's field: `color`, `roughness` (ORM green),
  `metallic` (ORM blue), `emissive`; `normal_scale` (1) leans a normal map's bumps more or less, and `occlusion_strength` (1)
  is how much of the ORM map's occlusion counts, both as in glTF. So a metal in an `OrmMap` needs `"metallic": 1.0`, and an `EmissiveMap` an
  `emissive` that isn't black. ORM red is occlusion, of indirect light only. A normal map is glTF's (green up the image).
  Its normals must be of unit length: where filtering or a mip blends bumps that disagree the average is shorter, and
  the standard surface turns that into roughness (`with_unseen_bumps()`), so distant bumps look rough, not polished.
  It uses the mesh's tangents, and derivatives of the UVs where there are none: shapes, runtime meshes, and every
  skinned model, whose tangents aren't posed.
  `UseShader` points a material at its Surface Shader (ADR 0013), a shader Asset for one file
  (`assets::LoadSurfaceShader(world, path)`; level JSON `"shader": {"path": "shaders/x.wgsl"}`), which draws it
  (see "Surface shaders"); a material without one draws with the engine's standard shader.
- **Texture upload** — the Renderer uploads an image Asset it hasn't seen with its `ImageData::sampler`, rewrites one
  whose `ImageData::version` moved (afresh when the size or sampler changed), and frees the GPU texture of an Asset that
  has left `RenderFrame::assets`. A file texture's sampler is mipmapped and bilinear, a runtime image's nearest unless its maker says otherwise.
  The upload happens the first Frame something draws it, once per way it is read: an albedo or emissive map's texels are
  decoded to linear before filtering and mips, while normal and ORM maps, the 2D list and a surface shader's own textures
  get them as stored. An image
  used both ways is on the GPU twice.
- **Runtime textures** — `assets::CreateImage(world, w, h, rgba, sampler)` makes an image Asset with no path, so a lit
  mesh can show a texture the game makes (`e.add<Albedo>(image)`) and keeps changing with `assets::UpdateImage`. The
  game owns it: removing the pair frees nothing, so `destruct()` it yourself. Sandbox example: the
  `RuntimeAlbedoQuad` in `CubeScene` (`games/sandbox/src/game/cube_scene.cpp`).
- **Runtime meshes** — `assets::CreateMesh(world, {positions, indices, colors, uvs})` makes a mesh Asset with no path;
  `e.add<UseMesh>(mesh)` draws it, lit, textured by the material's
  albedo and tinted by its vertex colors. `assets::UpdateMeshUVs` / `UpdateMeshColors` / `UpdateMesh` change it; positions and indices
  are fixed. The Renderer uploads it once, rewrites its colors and UVs when its version moves, and frees it once the
  Asset has left the list. The maker destroys it. Examples: a tilemap's baked grid, `TranslucentScene`'s wall.

## Environment light

The `Environment` singleton is the light that reaches a level from far away in every direction, so the sides the sun
doesn't reach aren't black. In a level's `"singletons"`:

```json
"environment": {"sky": [120, 150, 200, 255], "horizon": [150, 150, 150, 255], "ground": [70, 60, 50, 255], "intensity": 0.5}
```

- `sky`, `horizon` and `ground` are the colors straight up, level and straight down, blended in between as
  `environment_light.hpp` defines. Give all three one color for the same light from everywhere, in C++ with
  `Environment::Constant(color, intensity)`. A color left out is 120/130/150, and `intensity` 0.35.
- `rotation` turns it around the up axis, in radians. A gradient looks the same at any.
- `draw_background` (false by default) shows it behind the scene. Without it, the background is the clear color.
- An up-facing surface gets about two thirds `sky` and one third `horizon`; an upright one gets a fifth each of
  `sky` and `ground`, and the rest from `horizon`.

An `image` takes the gradient's place:

```json
"environment": {"image": "textures/environment/evening.hdr", "intensity": 1.0, "rotation": 1.5, "draw_background": true}
```

- It's an equirectangular Radiance `.hdr`: its middle is ahead (-z) and its right half to the right (+x). `rotation` turns
  it as a `Transform` would, so a quarter turn puts what was ahead on the left (-x). No other format works.
- In C++ it is an Asset Role on the singleton's entity:
  `world.entity<Environment>().add<EnvironmentImage>(assets::LoadTexture(world, path))`. Leaving a scene removes it.
- An image that is missing, broken or not an `.hdr` logs an error, and the gradient (its colors, or the defaults) is used.
- Light above 65000 is cut to that. Anything over 1024 x 512 is averaged down to it (512 x 256 on the web), so a
  bigger file only costs memory and load time.
- As a background it is as sharp as the cube map below: soft on a big screen. An orthographic camera looks the same way
  at every pixel, so it shows one flat color; use the clear color there.

The CPU turns the environment into 9 spherical harmonics when it changes (`GradientDiffuse`, or `ImageDiffuse` over a
64 x 32 copy of the image), which go up with the view's uniforms.
`indirect_diffuse()` looks them up by the shading normal and applies `intensity` and the surface's `occlusion`.

Surfaces also reflect the environment: sharply when smooth, blurred when rough. `EnvironmentFilter`
(`environment.wgsl`) draws it into a cube map, 256 texels a side (128 on the web), and filters a mip chain by
roughness. That runs only in a Frame whose `environment.version` isn't the one the cube holds, so
changing `intensity` or `draw_background` costs nothing and animating a color or `rotation` refilters every Frame; `RenderStats::environment_filtered`
says when it ran. `indirect_specular()` reads the mip for the surface's roughness, dimmed by `occlusion` too, along a
direction kept out of the surface where a normal map bends it in.

How much is reflected comes from a small table made at start-up (`brdf_table.hpp`), with the light a rough surface's
bumps pass on put back, and the diffuse part scatters only the rest. So a white surface, metal or not and at any
roughness, sends back exactly the light of an even environment, and never more. Direct lights put the bounced light back
too, so a rough metal is as bright under them, but their diffuse part isn't cut by what is reflected.

## Exposure and the tone curve

`PostProcess` is a reflected world singleton each level authors, in its `"singletons"`, in C++, or in a script with
`SetPostProcess()` (`SetEnvironment()` for the `Environment`):

```json
"post_process": {"exposure": 0.5, "tone_desaturation": 0.0, "bloom": 0.04}
```

- `exposure` brightens the scene's light by that many stops (EV): 1 doubles it, -1 halves it. 0 by default, and clamped
  to 8 either way. There is no auto exposure.
- `tone_desaturation` moves light too bright for the screen toward white. 0 by default; Khronos' own curve uses 0.15.
- `bloom` is the share of the picture's light that is spread around it ("Bloom" below). 0.04 by default; 0 turns it off.

A scene that sets none gets the defaults: leaving a scene removes `PostProcess` and `Environment` (`ResetLevelLook`), so
nothing carries over. Extraction copies it into `RenderFrame::post_process` in every scene.

The curve is Khronos PBR Neutral without its Fresnel offset (`tone_curve.hpp`, and `color.wgsl` for the shaders). A color
whose brightest channel is up to 0.76 is unchanged; past that the brightest channel is compressed under 1 and the others
keep their ratio to it, so hues hold. At desaturation 0 it has an exact inverse. Unlit colors, 3D lines and the clear
color are drawn as `inverse / exposure` and, at `bloom` 0, reach the screen as authored (`exact_color_test.cpp` compares
every 8-bit value). Above 0, bright saturated ones come out paler. The 2D list and the debug UI draw after the curve.

### Tuning a level's exposure

The debug UI's System Stats panel edits the fields live (`Exposure (EV)`, `Tone desaturation`, `Bloom`), whether or not the level
sets them. An edit lasts until the scene is left: write the value you settle on into the level's `post_process`.

Its `False color` checkbox (`ExposureDebug::false_color`, a reflected world singleton) replaces the 3D picture with how
bright its light is, after `exposure` and before the tone curve. Each pixel takes its color from its brightest channel,
the one the curve compresses by, counted in stops from middle gray (0.18). It shows the light the curve gets, bloom
included, so dark bands beside something very bright are its glow: set `Bloom` to 0 to judge the lighting alone. The 2D list and the debug UI keep their colors.

| Color | Stops from middle gray | Gray on screen, 0..255 | Reads as |
|---|---|---|---|
| purple | under -6 | 0 to 9 | black: no detail left |
| blue | -6 to -4 | 9 to 27 | deep shadow, detail hard to see |
| cyan | -4 to -2 | 27 to 60 | shadow |
| dark gray | -2 to -0.5 | 60 to 100 | darker midtones |
| green | -0.5 to +0.5 | 100 to 138 | middle gray |
| light gray | +0.5 to +2 | 138 to 221 | brighter midtones, up to a white wall in the sun |
| yellow | +2 to +4 | 221 to 252 | highlight, compressed by the tone curve |
| orange | +4 to +6 | 252 to 254 | nearly white, detail almost gone |
| red | over +6 | 255 | overexposed: white, or one flat bright hue |

A well-exposed scene is mostly grays and green, with cyan in its shadows and yellow on highlights. Large orange or red
areas want a lower `exposure` or dimmer lights; large blue or purple ones, a higher one or more environment light. Unlit
colors, 3D lines and the clear color show the level they have on screen, whatever the exposure, so white ones are red.

### Bloom

`PostProcess::bloom` replaces that share of every pixel's light with a blur of the light around it, so bright and emissive
surfaces glow. There is no threshold: it touches everything 3D, and only how bright a thing is decides how much it glows.
Light is moved, not added, so an even area keeps its color. It is mixed in before the exposure, which scales both alike;
the exposure doesn't change the glow's share. The 2D list and the debug UI come after it and never glow. A menu, which has
no 3D view, has none.

- **To make something glow**, raise its `emissive_strength`. At 0.04, light of 1 barely glows; try 10 and up.
- **Unlit colors, 3D lines and the clear color glow as bright as they look**, whatever the exposure. That is little up to
  250 of 255, but the last few levels stand for far more light: pure white counts as 20 times a white wall. At 0.04, a dark
  pixel right beside a large white unlit surface comes out at about 136 of 255, beside one of 250 at 43, and of 200 at 21.
  Use an off-white, or set `bloom` to 0 in a level whose flat colors must be exactly as authored.
- **A sun** in an `.hdr` background can be tens of thousands bright, and its glare then whites out the screen around it. Lower
  `bloom`, or use an image whose sun is dimmer.

How it works (`bloom_chain.hpp`, `webgpu/bloom.hpp`, `bloom.wgsl`): the multisampled color target is resolved, halved down a
chain of mips, and each mip blended back up into the next larger one. The first halving weighs its taps by a Karis
average, so one very bright pixel neither flickers nor makes blocks, and drops NaNs and infinities, which would otherwise
spread over the picture. Six sizes of blur glow, each with the same share: from about 360 rows down to 11, at any target
height, so the glow covers the same share of the screen in any window. A taller target has more mips above those. The
whole chain is one row, `bloom`, in the GPU timings; the resolve is part of `scene`. At `bloom` 0 there is no resolve, no
pass and no texture. `kSizes` in `bloom_chain.cpp` is the knob if a GPU is too slow for it.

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

### Spot lights

A `SpotLight` has a `PointLight`'s fields plus `inner_angle` (20), `outer_angle` (30) and `casts_shadows` (false;
"Point and spot light shadows" below). It shines along its `WorldTransform` forward, -Z, so its rotation and its parents' aim it, or
toward its `look_at` target. A parent's scale doesn't change the cone.

```json
{
  "name": "Spot",
  "components": {
    "transform": {"position": [2.0, 4.0, 0.0]},
    "spot_light": {"color": [255, 235, 200, 255], "intensity": 2.0, "range": 8.0, "inner_angle": 15.0, "outer_angle": 25.0}
  },
  "refs": {"look_at": "Statue"}
}
```

**The angles are in degrees from the cone's axis to its side**, so an `outer_angle` of 30 is a beam 60 degrees across
(a camera's `fov` is measured across). The light is a point light's within the inner angle and fades to none at the
outer one. `EffectiveCone` (`spot_cone.hpp`) holds the outer angle to 0 to 80 and the inner one to 0 to the outer; equal
angles give a hard edge.

Spot lights share the point lights' clusters and budgets, listed by the sphere of their `range`: a narrow cone costs
what a point light of that range does.

### Point and spot light shadows

With `casts_shadows` on, whatever has `Material.cast_shadow` on dims that light behind it, as with the sun's shadows.
A spot light has a map, a point light six, one for each side of a cube around it, all in one texture, the shadow atlas
(`shadow_atlas.hpp`, ADR 0014):

- At most `RenderSettings.max_shadowed_lights` (8) lights in view cast at once, a point light counting as one,
  picked in the order the budgets below
  keep lights (`PickShadowedLights`). The others shine without shadows.
- The first 6 maps are a quarter of the atlas wide, the next 18 an eighth, the rest a sixteenth: 1024, 512 and 256 texels
  on desktop, half that on the web. All six of a point light's are one size, so only the most important light has the
  largest. A light keeps its place until it moves to another size, when its edges turn sharper or softer.
- A spot light's map covers the cone, so **a wide cone's shadows are blurry**:
  at an `outer_angle` of 30 a texel of a 1024 map is
  1 mm wide for each meter from the light, at 80 it is 11 mm. Things only a few texels high lose their shadows, so keep
  a shadowed light's `outer_angle` under 60. A point light's six each cover 90 degrees across, 2 mm for each meter.
- A caster within 5 cm of the light (`kLightNear`) casts nothing. One around the light, such as a closed lamp, blocks it:
  turn its `cast_shadow` off.
- A map is drawn again only when something in it changed: a caster came, went or moved (what shapes its shadow counts,
  such as its mesh, pose or cutout texture), or the light moved or took another place in the atlas. Its color and
  `intensity` don't count, so a flickering torch is free. Without an authored `range` its range changes with the
  intensity; the maps then reach to the next power of two in meters, and are drawn again only when the range crosses
  one. `RenderStats::shadow_tiles_drawn` ("light tiles redrawn" in
  System Stats) says how many were: 0 while nothing moves. A caster whose surface shader has a `vertex_offset` redraws
  the maps it is in every Frame. With no shadowed light in view nothing is compared or drawn, and there is no atlas until
  the first.

**Cost.** The Cube scene (desktop, RTX 3080 Ti, 1280x720, uncapped, 2026-12-29), alone and with its stress
test's 20,000 cubes, set to cast for this (they normally don't) and within reach of nearly every light. The GPU row is
`shadow atlas`:

| Shadowed lights | Whole Frame | Whole Frame, 20,000 casters | Culling and grouping on the CPU, 20,000 casters | Atlas on the GPU, 20,000 casters |
|---|---|---|---|---|
| none | 0.80 ms | 13.3 ms | 5.4 ms | none |
| 1 spot light | 0.80 ms | 13.5 ms | 5.4 ms | 0.03 ms |
| 8 spot lights | 0.85 ms | 15.0 ms | 6.3 ms | 0.12 ms |
| 1 point light | 0.87 ms | 15.4 ms | 6.8 ms | 0.15 ms |
| 8 point lights | 1.06 ms | 26.6 ms | 13.2 ms | 1.07 ms |

That is with every map drawn each Frame. Keeping them, 8 point lights (48 maps) with the 20,000 casters take:

| Casters | Whole Frame, every map drawn | Whole Frame, maps kept | Maps drawn |
|---|---|---|---|
| still | 26.2 ms | 13.8 ms | 0 |
| one moves | 26.1 ms | 20.3 ms | 10 |
| 8,000 move | 26.5 ms | 27.0 ms | 34 |

Finding out what changed is 0.45 ms of that (0.8 ms with 8,000 moving), `RenderStats::shadow_track_ms`. A mover redraws
a map of every light it is in range of, with all that map's casters, so with many casters **give shadowed point lights a
short `range`**: what is out of its reach costs next to nothing. Chrome, drawing every map, took 0.95 ms without, 0.99 ms
with 1 and 1.12 ms with 8 point lights, and 15.3, 17.9 and 35.6 ms with the 20,000 casters.

Sandbox example: `ShadowsScene` (`games/sandbox/src/game/shadows_scene.cpp`,
`games/sandbox/assets/levels/shadows_demo.level.json`), with the sun's shadows beside them.

### Budgets and cost

**Budgets** (`engine/render/light_clusters.hpp`) apply to what is in view, not to what is authored: 512 visible lights
per Frame (`kMaxVisibleLights`) and 64 per cluster (`kMaxLightsPerCluster`). Over either, the most important lights are
kept, by intensity over squared distance to the camera, with ties broken by entity id so a still view doesn't flicker
(`SortLightsByImportance`, a pure function every budget picks from). Each budget logs a warning the first time it is
exceeded. A cluster over its budget drops lights its neighbors may keep,
so a seam can show along a tile's edge: use smaller ranges there.

**How it works.** Each Frame `ExtractLights` puts every `PointLight` and `SpotLight` in `RenderFrame::lights`. The Renderer calls
`BuildLightClusters`, which culls the lights to the camera and lists them per cluster: 16 x 9 screen tiles by 24 depth
slices, exponential in depth from 2 m to 250 m, with the first and last slices covering everything nearer and farther.
The lights, the cluster ranges and the light indices go up as storage buffers, which `lighting.wgsl` reads.

**Cost.** `RenderStats` and the `render.lights.*` profiler plots hold the light counts, the dropped counts and the CPU
time of the cluster build. Frame times of the sandbox's Many Lights scene:

| Lights in view | Whole Frame, desktop (RTX 3080 Ti, 1280x720, uncapped) |
|---|---|
| 4 | 0.57 ms |
| 64 | 0.60 ms |
| 256 | 0.70 ms |
| 512 | 0.85 ms |
| 256, plus 2000 out of view | 1.14 ms |

Two runs agree within 0.01 ms (2026-12-29). Chrome on the same machine holds the page's 16.7 ms at every count. The
cluster build takes about 0.1 ms for 256 lights and 0.2 to 0.3 ms for 512.

Sandbox example: `LightsScene` (`games/sandbox/src/game/lights_scene.cpp`,
`games/sandbox/assets/levels/lights_demo.level.json`).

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

`ExtractLines` (`OnStore`, every scene) moves the queue into `RenderFrame::lines`, which empties it: a line shows for
one frame, so push it every frame you want it seen. The Renderer draws them inside the first view's 3D pass,
depth-tested against the scene, so geometry in front of a line hides it. They draw after the opaque items and write depth like
them, so a `Translucent` entity in front of a line blends over it. With no camera there's no 3D pass and the
lines go undrawn. Lines are
one pixel wide and unlit; there's no thickness. Sandbox example: `CubeScene` draws a line behind the falling cube and one that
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

A `Translucent` entity's items are flagged `kTranslucent` and skip the opaque passes. The Renderer draws them after all
opaque geometry, alpha-blended, with depth test on and depth write off, so they never hide what draws after them. It
sorts them back to front by the distance from the camera to the center of each item's bounding sphere
(`SortTranslucent`, for each view), so overlapping translucent objects composite in the right order. Items at the same
distance draw by entity, then part, never by the Frame's order, so an archetype table move can't make them flicker. `Material.unlit` gives the flat color a preview usually wants; a tint
and an albedo work as on the opaque path. Removing the tag returns the entity to the opaque passes.

Limits:

- **Per-object sort, not per-triangle.** Two translucent objects that intersect, or whose centers sort the wrong way
  round (a long object beside a small one), can blend in the wrong order where they overlap. One concave model seen
  through itself can show its far faces over its near ones; a capsule's body and caps blend over each other at the
  seams.
- **Little instancing**: only neighbors in the sorted order that share a material and shape share a draw call, so keep
  the count small (tens, not thousands).
- **Culled like opaque items**, by their bounds.

Sandbox example: `TranslucentScene` (`games/sandbox/src/game/translucent_scene.cpp`,
`games/sandbox/assets/levels/translucent_demo.level.json`).

A runtime mesh's vertex alpha is plain opacity in every engine shader.
`TranslucentScene`'s wall is a half-opaque, unlit runtime mesh with an `alpha_cutoff` of 0.5.

## Hidden

Add the `Hidden` tag to hide an entity and everything under it in the `ChildOf` hierarchy: extraction drops every
`DrawItem` of the subtree (shapes, models, runtime meshes, particles) and every light in it, so hidden things cast no
shadows and emit no light. Remove the tag and they come back on the next Frame. Only rendering changes: systems,
physics, audio, UI widgets (which keep their own visibility) and the `LineQueue` carry on.

```cpp
funnel.add<render::Hidden>();    // the funnel and its children stop drawing
funnel.remove<render::Hidden>(); // and draw again
```

Level JSON: `"hidden": {}`. Scripts: `SetHidden(entity, true)` / `SetHidden(entity, false)`.

Flecs's `Disabled` is not a way to hide: it skips the entity in systems, and rendering doesn't inherit it, so a
disabled parent's children still draw. Use `Hidden` (with `Disabled` too, when the subtree's systems should stop).

Extraction reads it through its cached queries, with a `.without<Hidden>().self().up(ChildOf)` term: free while nothing
toggles. Adding or removing `Hidden` rematches those queries once, on the next Frame (about 0.6 ms at 5,200 items, 3 ms
at 20,000), so toggle it on state changes, not every Frame.

## RenderFrame and extraction

Each Frame, the `RenderFrame` singleton (`render_frame.hpp`) holds the whole Frame as plain data (ADR 0010): `views`,
`draws`, `materials`, `skins`, `joint_matrices`, `lights`, `environment`, `post_process`, `assets`, `lines`, `canvas`, `debug_ui` and `settings`. It is
reused from Frame to Frame, vectors cleared and capacity kept. App hands it to `Renderer::Render` once per Frame, after
the world has run and before the window presents; the Renderer keeps no pointer into it afterward. A world with no
Renderer (a server, the tests) still fills it.

- **Who fills it.** `ClearRenderFrame` is the first `OnStore` system and runs in every scene. Then, in `GameScene`s,
  `ExtractView`, `ExtractLights`, `ExtractCubes` / `Spheres` / `Quads` / `Capsules` and `ExtractMeshes` fill it, and
  `ExtractAssets` lists every live Asset and `ExtractLines` moves the `LineQueue` in every scene (menus draw textures and
  fonts too). The UI module's `UIExtractDrawList` (`OnUIFlush`) moves the 2D list into `canvas`, and the debug UI module
  (`OnDebugUI`) sets `debug_ui` to the debug UI's finished frame. None is `Pausable`, so a paused world still shows
  what a non-Pausable system moves. They run on one thread and append in query order.
- **Never culled.** Every drawable entity that isn't `Hidden` is in `draws`, seen or not, so a pass with another view
  (a shadow) still finds an off-screen caster. There is no Camera gate: a world with no Camera still extracts its
  draws, and `views` is empty.
- **`DrawItem`** — `{shape, shape_size, mesh, material, transform, bounds, flags, entity, part, extra,
  part_material}`. A cube, sphere, quad or capsule is one item with its own size in `shape_size`, out of the transform.
  A `UseMesh` model is one item per part (`assets::MeshParts`, in file order), each bounded by its part (by the
  posed sphere for a posed model), with `part_material` indexing `materials` for the part's material Asset
  (`kNoPartMaterial` for none); a posed model (one with a `SkeletonPose`) has `extra` index its one `skins`
  entry, shared by all its parts; a runtime mesh is one item whose version is its
  `assets` entry's. `Translucent` is a flag (also set for a part whose glTF material blends), as are the Material's
  `cast_shadow`, `double_sided` and `unlit`. `bounds` is a world-space sphere.
- **Materials** are resolved once per Frame per material entity (a `RenderWith` target, or a parent's), shared by every
  item drawing with it, and once per entity for an inline `Material`; each model part's material Asset is resolved once
  per Frame too. A material entity's textures and Surface Shader
  are its Asset Role targets, inherited through `IsA`. A shape with no material source draws plain white, lit; a model
  with none isn't extracted, nor a skinned one whose animation set has no clips.
- **Skins** — `SkinPose {entity, mesh, joint_offset, joint_count, pose_version}`, one per
  posed model (`entity` is the drawn entity, with generation):
  `joint_count` matrices of `joint_matrices` from `joint_offset` are the `SkeletonPose`'s joints in model space, each a
  `JointMatrix` (3x4 affine as three rows, `ToJointMatrix`); `pose_version` changes only when they do. A model with no
  skin (or not yet posed) has no entry and draws in its bind pose.
- **Views** — the first `Camera` only, as `View {id, view, proj, projection, viewport, target}`: `id` is the camera
  entity, the projection uses the Canvas aspect, and `target` 0 is the Canvas. The Renderer draws a view between the
  fixed clip planes `kClipNear` and `kClipFar` (`ReversedZProjection`). With no camera, `ExtractView` logs once.
- **Lights** — every `DirectionalLight`, `PointLight` and `SpotLight` that isn't `Hidden`, unsorted and in authored units
  (but a `range` is `EffectiveRange`, a spot light's cone `EffectiveCone` and its direction unit length). `post_process` is the `PostProcess`, in range. `environment` is the
  `Environment`, its `image` Asset, and a `version` raised by any change but one of `intensity` or `draw_background`: what the Renderer derives from the
  rest is good for as long as the version stays.
- **Assets** — `{id, kind, version, data, path, model, parts}` for every live Asset; `data` points at its CPU data
  until the next extraction, and a mesh's `parts` (and a model file's `model`, its `MeshAsset`) likewise.
- **Settings** — `clear_color`, which the Renderer clears the Canvas to, the `RenderSettings` in range
  (`msaa_samples`, `shadow_cascades`, `shadow_map_size`, `shadow_atlas_size`, `max_shadowed_lights`,
  `depth_prepass`), and `canvas`, the Canvas size
  (the `window::Canvas` singleton's) that views' viewports and the 2D list are in; kept from Frame to Frame.

## Render settings

`RenderSettings` (`render_settings.hpp`) is a reflected world singleton holding the game's render quality: one setting
for the whole game, not per level. Extraction copies it into `RenderFrame::settings` each Frame.

| Field | Meaning |
|---|---|
| `msaa_samples` | MSAA samples per pixel of the 3D targets: 1 (off) or 4 (the default). Any other value draws with 4. |
| `shadow_cascades` | Shadow maps the directional light's shadows are split over by distance, 1 to 4 (the default). Each draws its casters again. |
| `shadow_map_size` | Texels along each side of one, 256 to 4096. 2048 by default, 1024 on the web. Memory is 4 bytes a texel: 64 MB for four of 2048. |
| `shadow_atlas_size` | Texels along each side of the texture the point and spot lights' shadow maps share, 1024 to 8192 (the most every WebGPU device takes). 4096 by default, 2048 on the web: 64 MB and 16 MB, taken when the first of them casts. |
| `max_shadowed_lights` | Point and spot lights that cast shadows at once, 0 to 16. 8 by default. |
| `depth_prepass` | Draws every opaque surface's depth first, so each pixel is shaded once, for what shows. The picture is the same. Off by default: Sandbox's light table and Cube stress ran slower with it. It can pay off where costly surfaces hide each other. |

Set it three ways:

- **Code**: `world.set<render::RenderSettings>({.msaa_samples = 1});`
- **Game JSON**: the game's `config/render.json`, read when the render module starts, each field optional; an unknown
  field or a bad value is logged and its default kept. The file is the same on desktop and web, so leave
  `shadow_map_size` and `shadow_atlas_size` out to keep each one's default. Sandbox's is `games/sandbox/assets/config/render.json`:

  ```json
  {"msaa_samples": 4, "shadow_cascades": 4}
  ```

- **Live**: the debug UI's System Stats panel has `4x MSAA` and `Depth prepass` checkboxes and sliders for the shadow settings.

The Renderer rebuilds its targets and re-derives its pipeline warm-up when the sample count or the depth prepass changes, and remakes the
shadow maps and the atlas when their count or size does. A shadow setting out of range set from code is clamped.

## Shadow debug views

`ShadowDebug` is a reflected world singleton, off by default. The debug UI's System Stats panel has a checkbox for each
field:

- `color_cascades` tints every lit surface by the cascade its shadow is read from: red is the nearest, then green, blue
  and yellow. A uniform switches it, so it compiles no pipelines.
- `draw_frustums` outlines the box each cascade holds, in the same colors, the pyramid each spot light's map holds,
  in the light's color, and a small cube around each point light, whose sides are what its six maps look through.
  The camera is inside the nearest cascades, so look for their far edges.
- `show_atlas` shows the point and spot lights' shadow atlas in the panel: brighter is nearer the light,
  blue is where nothing
  casts. The picture is made only while the panel shows it.

The GPU Timings panel lists what drawing the maps costs as two rows, `sun shadows` and `shadow atlas`. The
second has nothing to time in a Frame that redraws no tile.

## Surface shaders

A material's own look is a surface shader (ADR 0013): one WGSL file holding
`fn surface(in: SurfaceIn) -> SurfaceOut` (the contract is `assets/shaders/wgsl/surface.wgsl`), listed in the
`shaders.json` beside it. The engine's are in the root assets' `shaders/wgsl/`; a game keeps its own in its own assets
with its own `shaders.json` (the Sandbox's: `games/sandbox/assets/shaders/sandbox/`). An entry declares the shader's
interface:

```json
{ "path": "stripes.wgsl", "flags": ["STRIPES"], "textures": ["pattern"],
  "params": { "frequency": { "type": "f32", "default": 6.0 }, "stripe_color": { "type": "color" } } }
```

- **Flags** (up to 4) are WGSL `const` bools, compiled into every combination.
- **Textures** are read as `tex_<name>` with `samp_<name>`: up to 3 beside the 4 PBR maps, or 7 with
  `"pbr_maps": false`, which also leaves out `standard_surface()` (it reads the maps).
- **Params** (`f32`, `vec2`, `vec3`, `vec4`, `color`; a color is authored in 0..255 and read in 0..1) are members of
  the material block, read as `material.<name>` beside the engine's `material.color`, `emissive` (times its
  strength), `alpha_cutoff`, `metallic`, `roughness`, `normal_scale` and `occlusion_strength`, whose names a param can't take.
- **Colors are linear** in a shader: the albedo map, material and vertex colors and `color` params arrive converted, and
  `albedo` and `emissive` are linear. The shader's own textures arrive as stored, since they may hold data: pass a color
  one through `srgb_to_linear()`.

The engine generates the material group (group 2) from the entry (`gfx::MaterialDeclarations`), so a file never names a
`@group` or `@binding`. The shader Asset carries its entry (`assets::SurfaceInterface`); each own texture is bound
through an Asset Role made at runtime, `assets::SurfaceTextureRole(world, "pattern")` (`SurfaceRole::pattern`,
exclusive). A level sets them per material:

```json
"shader": { "path": "shaders/sandbox/stripes.wgsl", "flags": ["STRIPES"],
            "textures": { "pattern": "textures/checker.png" }, "params": { "frequency": 4.0 } }
```

The flags and params land in `SurfaceInputs`; a param left out takes the manifest's default. An unknown flag, texture
or param, or a value that doesn't fit its param's type, logs one line naming the material and the key and is ignored.
Each load of a level reads the manifest again, so editing `shaders.json` and loading the scene again takes effect
without a rebuild; a changed entry makes the Renderer compile the shader afresh. A shader whose manifest doesn't list
it, or that fails to compile, draws magenta. `surface_shaders_test` compiles every entry of every manifest (the
engine's and each game's) in every flag combination on Dawn's Null device.

## Pipeline warm-up

The Renderer keys its surface pipelines by `gfx::SurfacePipelineKey` (shader, pass kind, flags, raster state,
sample count, depth bias, whether it follows a depth prepass). Whenever the Frame's asset list changes version (`AssetListVersion`: an Asset added, removed or
changed, a scene load), the sample count or the depth prepass changes, or the first light starts or the last one stops casting, it derives the
pipelines that Frame's draws use (`DeriveWarmUp`: each material times the pass kinds, flags and raster states of its
draws, off-screen ones included, and the depth-only ones of its shadow casters and of the depth prepass) and starts them
with `CreateRenderPipelineAsync`, so they compile in parallel off the Frame's path. Nobody writes the list by hand. A
draw whose warmed pipeline is still compiling waits for it on desktop (Dawn's `TimedWaitAny`), which is what a scene's
first Frame does. A draw whose pipeline isn't ready otherwise (never warmed, or still compiling in a browser, which
can't wait) gets one made synchronously that Frame, with a warning in debug UI builds:
`[render] Pipeline 'standard.wgsl opaque pass, UNLIT, 4 samples' was not in the warm-up; created synchronously this Frame`.
Draws are never skipped, so images and tests stay deterministic. A pipeline that first shows up while the asset list
stays put (an entity spawned later with a material whose flags no draw used yet, one turned `Translucent` or mirrored)
misses the warm-up and takes that synchronous path.

## The Renderer

`Renderer` (`renderer.hpp`) has one call, `Render(const RenderFrame&)`, and `Stats()`, which App copies into the
`RenderStats` singleton after each Render (zero in a world with no Renderer). `EngineContext::SetRenderer` installs it
once the window is open, and the context destroys it before the window closes. The `WebGpuRenderer` (`webgpu/`) draws, in order:

1. **Assets.** Each kind's `AssetCache` diffs `RenderFrame::assets` against the GPU copies (`webgpu_meshes.hpp`,
   `webgpu_textures.hpp`): it uploads what is new, rewrites what is newer, and frees what is gone.
2. **Skinning**: one compute pass poses the models whose pose moved ("Skinning" above).
3. **The environment filter**, only when the environment changed ("Environment light" above).
4. **The sun's shadow maps**, a depth-only pass per `SunShadowViews` view, one for each cascade, into a layer of a
   `depth32float` array: the items `CollectCasters` keeps, batched by pipeline and mesh. None when the light casts nothing.
   Then the point and spot lights' (`LocalShadows`), a tile per map, in one pass over the shadow atlas: only the tiles
   something changed in. `DrawTracker` compares the Frame's casters with the last one's and `ShadowTileCache` picks the
   tiles they touch; the rest are neither culled for nor drawn. `RenderStats::shadow_views` counts the maps in use,
   `shadow_tiles_drawn` the tiles drawn.
5. **The depth prepass**, only with `RenderSettings.depth_prepass`: the depth of the opaque items, at the 3D pass's sample
   count. The 3D pass then loads that depth and shades an opaque item only where it is at that very depth (compare
   `equal`), so both passes must place a vertex and discard a cutout's fragment alike: they run the same shader module.
   Its depth target can be read by a shader.
6. **The 3D pass** of `views[0]`, when there is one, into RGBA16F linear color and reversed-Z depth targets of
   `RenderSettings.msaa_samples` samples: lighting (one `DirectionalLight`, `MainDirectionalLight`, and its shadow, plus the
   clustered point lights), then the opaque items `SplitDrawPasses` keeps, one instanced draw per run that shares a
   pipeline, textures and mesh part; the sky, where nothing opaque is, when the `Environment` draws its background
   (`sky.wgsl`); the lines; and the translucent items, farthest first.
7. **Bloom**, unless the level sets it to 0 ("Bloom" above): the 3D pass also resolves its samples into a texture, which a
   chain of small passes blurs. The output step itself never reads the resolve.
8. **The output step**, which mixes the bloom in, exposes, tone-maps and sRGB-encodes the color target into the Canvas's letterbox on the
   window's surface. With MSAA it reads the samples and tone-maps each before averaging them, so a very bright sample
   can't take over an edge's pixel.
9. **The Canvas list** (`canvas`), over it ("The Canvas" below).
10. **The debug UI** (`debug_ui`, `webgpu_imgui.hpp`) last, over the whole window.

Its pipeline cache (`surface_pipelines.hpp`) is warmed up ahead of the draws ("Pipeline warm-up" above). The pure CPU
half (`bloom_chain.hpp`, `render_passes.hpp`, `shadow_views.hpp`, `shadow_atlas.hpp`, `draw_tracker.hpp`, `shadow_tile_cache.hpp`, `draw_batches.hpp`, `asset_cache.hpp`, `light_clusters.hpp`, `pipeline_warm_up.hpp`, `skin_regions.hpp`,
`canvas_batch.hpp`) is tested without a GPU; `tests/render_images/` compares what it draws with goldens.

## The Canvas

Layout, the mouse and the 2D list stay in Canvas units (1280 x 720 in every game), so no layout moves; the Renderer
draws at the window's real pixels (the device pixel ratio on the web), so UI and 3D are sharp.

- **The letterbox** (`window/canvas_fit.hpp`): `window::FitCanvas` fits `settings.canvas` into the surface as large as
  it goes at its own aspect ratio, centered, in whole pixels. Its one `scale` and offset map Canvas units to window
  pixels (`ToWindow`) and back (`ToCanvas`). The color and depth targets are the letterbox's size; the output step draws
  into it and leaves black bars. The window maps the mouse back through the same fit,
  made in the surface's pixels, so a click lands on what was drawn under it; imgui takes its input in window units.
- **The 2D list** (`canvas_batch.hpp`, `webgpu/webgpu_canvas.hpp`, `canvas.wgsl`): one instanced quad pipeline.
  `BuildCanvasDraws` turns each command into an instance in window pixels: rects, rounded rects, outlines, lines,
  circles and triangles anti-aliased by their signed distance, and textured rects sampling their texels (wrapped
  as their sampler says) in the same stream. The rules games were laid out with: the corner radius is roundness times half the shorter
  side, a rect's outline is inside it and a rounded rect's outside it, and an outline wider than the rect is cut to
  half its shorter side. A batch breaks only where the texture (an image or a font's atlas) or the clip changes (a
  shape joins any batch); a clip becomes a scissor rect in window pixels, cut to the clips around it and to the
  letterbox, which is also the scissor with no clip open, so nothing 2D draws on the bars. It draws after the output
  step, straight onto the surface, and blends on its 8-bit sRGB-encoded values.
- **Text** (`font/font_atlas.hpp`, `WebGpuCanvas::SyncFonts`): each font Asset in the Frame gets a single-channel SDF
  atlas of its printable ASCII and Latin-1 glyphs (`font::BuildSdfAtlas`, stb_truetype, 48 px with 6 texels of field),
  built from its file when the Asset appears (the engine's own font from the binary) and freed when it leaves. No
  glyph is added on demand. A `Text` command becomes one glyph instance per inked glyph, placed by `font::LayoutText`,
  the same walk `MeasureText` measures with (advances, kerning, spacing, `'\n'`), so drawn text is exactly as wide as
  measured text at any Canvas scale. The fragment turns the field into coverage over one window pixel, so the edge
  stays sharp at every size. Text in a font with no atlas (its file isn't a font) draws nothing.

## Structure

- **render_frame.hpp** — the `RenderFrame` singleton and the types it holds (`DrawItem`, `RenderMaterial`, `SkinPose`,
  `View`, `RenderLight`, `FrameAsset`).
- **render_extraction.hpp/cpp** — the systems that clear and fill the `RenderFrame`.
- **skeleton_posing.hpp/cpp** — `AttachSkeletonPoses` and `PoseSkeletons`, which keep each skinned model's
  `animation::SkeletonPose` current.
- **render_components.hpp** — plain-data components: shape primitives, `Material`, the texture Asset Roles (`Albedo`,
  `NormalMap`, `OrmMap`, `EmissiveMap`), the `EnvironmentImage`, `UseMesh` and `UseShader` Asset Roles,
  `RenderWith` (relationship tag), `LookAt` (relationship tag), lights (`Environment`, `DirectionalLight`, `PointLight`,
  `SpotLight`),
  `PostProcess` (a level's exposure, tone and bloom settings), `Camera`, and the `Translucent` tag.
- **point_light_range.hpp** — the distance at which a `PointLight` ends.
- **spot_cone.hpp** — the cone a `SpotLight` is drawn with, and how it fades.
- **line_queue.hpp** — `Line3D` and the `LineQueue` singleton.
- **renderer.hpp** — the `Renderer` interface; **webgpu/** — the `WebGpuRenderer` (`webgpu_renderer.hpp`: the Frame's
  passes), its `SurfacePipelines`, `EnvironmentFilter`, `Sky`, `Bloom`, `ShadowMaps`, `ShadowAtlasView`, `WebGpuCanvas`, `WebGpuImGui`, mesh and texture uploads, and the
  `RecoveringRenderer` that replaces it after a device loss.
- **render_passes.hpp/cpp** — the Renderer's pure CPU half: the draw projection, the main directional light, and the
  split of the Frame's items into passes (culling, the translucent sort).
- **shadow_views.hpp/cpp** — the views shadow maps are drawn from (the sun's cascades, a spot light's cone, a point
  light's six faces), worked out
  from the camera and the light, and the items that cast into each.
- **shadow_atlas.hpp/cpp** — which point and spot lights get shadow maps (`PickShadowedLights`) and where
  they lie (`ShadowAtlas`).
- **shadow_debug.hpp/cpp** — the `ShadowDebug` singleton and the outlines of what the shadow maps hold ("Shadow debug views").
- **draw_batches.hpp/cpp** — `DrawBatcher`: groups one view's draws into instanced draw calls.
- **environment_light.hpp/cpp** — the `Environment` gradient's definition and its diffuse light, as SH9.
- **environment_image.hpp/cpp** — how an `.hdr` image lies around the scene, and its diffuse light, as SH9.
- **brdf_table.hpp/cpp** — how much of the environment a surface reflects, by roughness and view angle.
- **tone_curve.hpp/cpp** — the tone curve, its inverse and the exposure scale, as `color.wgsl` has them.
- **render_settings.hpp/cpp** — the `RenderSettings` singleton and its `config/render.json`.
- **pipeline_warm_up.hpp/cpp** — the surface pipelines a Frame needs (`DeriveWarmUp`) and the asset list's version.
- **skin_regions.hpp/cpp** — `SkinRegions`: each posed model's region of the skinning pass's pool, and which
  models it poses this Frame.
- **part_material.hpp/cpp** — what a model part draws with: its material Asset under its entity's material (the glTF
  overrides).
- **draw_tracker.hpp/cpp** — `DrawTracker`: which shadow casters came, went or moved since the last Frame.
- **shadow_tile_cache.hpp/cpp** — which tiles of the shadow atlas have to be drawn again for it.
- **asset_cache.hpp** — a Renderer's GPU copies of one kind of Asset, diffed against the Frame's list.
- **light_clusters.hpp/cpp** — the light importance sort and the clustered-light build (ADR 0009).
- **shape_mesh.hpp/cpp** — the unit shapes (cube, sphere, plane, cylinder) built on the CPU, and `ForEachUnitPart`,
  which splits a shape item into them (a capsule is three). The Renderer draws with them.
- **canvas_batch.hpp/cpp** — `BuildCanvasDraws`: the 2D list as window-pixel SDF instances and batches, for the
  Renderer's `WebGpuCanvas` (`webgpu/webgpu_canvas.hpp`).
- **frustum.hpp/cpp** — the view frustum's cull test.
- **render_stats.hpp** — `RenderStats`, what the last Render did, readable over the Remote API
  (`engine.render.RenderModule.RenderStats`, all but `gpu_name` and `gpu_passes`), including GPU time per pass (`gpu_timing`,
  `gpu_passes`; `src/engine/gfx/README.md`), which `RenderStatsPlot` plots as `gpu/<pass>`
  in ms, the adapter for the debug panel's GPU line (`gpu_name`, `gpu_software`), `skins_posed` (models the skinning pass posed), `environment_filtered`, `shadow_tiles_drawn`, and `draws_skipped`: what the Renderer left out because its shader was still compiling or failed (the
  image tests, `tests/render_images/`, draw until a Frame has none).
- **render_module.hpp/cpp** — reflection, scripting registration (`ScriptTraversal` tagging), observers, systems.
- **render.hpp** — public umbrella header.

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
    .set<engine::render::Material>({.color = {200, 120, 60, 255}, .cast_shadow = true});

// Optional: diffuse texture and/or surface shader on the material entity
engine::assets::UsePath<engine::render::Albedo>(mat, dataDir + "/textures/checker.png");
// mat.add<engine::render::UseShader>(engine::assets::LoadSurfaceShader(world, dataDir + "/shaders/water.wgsl"));

// Link the renderable to its material
e.add<engine::render::RenderWith>(mat);
```

The shape component describes the base primitive; the `WorldTransform` matrix is applied on top.

### Many entities, each with its own colour (hordes, tile grids, hit flash)

Put a plain `Material` on each entity instead of a `RenderWith` target. Extraction reads an inline `Material` as a
table column (the fast path), and the Renderer still instances every item with the same mesh into one draw call,
because colour is per instance. A unique material entity per renderable puts every entity in its own
table and falls back to a per-entity relationship lookup. To tint one instance (a hit flash), change its `Material.color`
in place.

```cpp
// A crab: a root with a Transform, and child spheres that each carry their own tint.
world.entity().child_of(crab)
    .set<spatial::Transform>({.position = {0.85F, 0.5F, 0.7F}})
    .set<render::SpherePrimitive>({.radius = 0.32F})
    .set<render::Material>({.color = {216, 69, 43, 255}});
```

Working example: `games/crabnado/src/horde.cpp`. `RenderStats` (`batched`, `draw_calls`, `instances`) confirms the
batching at runtime.

