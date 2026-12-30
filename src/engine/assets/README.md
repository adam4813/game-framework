# Asset System

Asset ownership for the engine (ADR 0012). Textures, meshes, materials, animation sets, shaders, sounds and music are
**Assets**:
entities that hold their data on the CPU, shared by path and refcounted by the **Asset Role** pairs that point at them.
Fonts are Assets too, owned by the font module (`src/engine/font/`), which makes them with `LoadPathAsset` and
`NewRuntimeAsset`.

## Structure

- **assets_components.hpp** — `AssetKind`, `AssetPath`, `AssetRole`, `AssetUsers`, the CPU data (`ImageData`,
  `MeshData`, `MeshAsset`, `MeshBounds`, `MeshParts`, `AnimationClips`), the `PartMaterial` role, the `TextureSampler`,
  the `AssetType` enum, and the `AssetRegistry` singleton.
  Every Asset, path or runtime, carries its `AssetKind`, so the render module's `ExtractAssets` lists them all in the
  `RenderFrame`.
- **assets_module.hpp/cpp** — `AssetsModule` (owns the registry and the `assets` root), the Asset API (`LoadTexture`,
  `LoadMesh`, `LoadAnimationSet`, `LoadSurfaceShader`, `LoadSound`, `LoadMusic`, `RegisterAssetRole`, `Use`, `UsePath`,
  `PathOf`), the runtime Asset API (`CreateImage`, `UpdateImage`, `CreateMesh`, `UpdateMeshUVs`,
  `UpdateMeshColors`, `UpdateMesh`, the `OwnedBy` relationship) and the helpers a module that owns an Asset kind builds on (`LoadPathAsset`,
  `NewRuntimeAsset`).
- **material.hpp/cpp** — what a surface looks like: `Material`, `Translucent`, the texture Asset Roles (`Albedo`,
  `NormalMap`, `OrmMap`, `EmissiveMap`), and `UseShader` with its `SurfaceInputs`. `render::RenderWith` is how a drawable
  finds the entity that holds them.
- **runtime_asset_scripts.hpp/cpp** — the runtime Asset API for scripts (`self.CreateImage(...)`).
- **gltf_importer.hpp/cpp** — the engine's one glTF importer: `ImportGltfModel` (mesh, materials, images) and
  `ImportGltfClips`, pure functions over a file with no world, window or GPU. It parses files with cgltf, whose
  one implementation is in gltf_importer.cpp.
- **model_assets.cpp** — `LoadMesh` and `LoadAnimationSet`: the importer's data made into the mesh, material, image and
  animation-set Assets of a model file.
- **image_file.hpp/cpp** — `DecodeImageFile` / `DecodeImageBytes`: an image file's (or an
  embedded image's) pixels on the CPU, with no window or GPU, decoded by stb_image (PNG, JPEG, BMP, TGA, GIF
  and Radiance .hdr).
- **assets.hpp** — Public umbrella header.

## Texture Assets

```cpp
// The texture Asset for a path: made on first use (the file decoded on the CPU), the same entity after that.
const flecs::entity texture = engine::assets::LoadTexture(world, "textures/x.png");
material.add<engine::assets::Albedo>(texture);

// Or in one call; an empty path removes the role.
engine::assets::UsePath<engine::assets::Albedo>(material, path);

// A headless world knows the real size.
const auto& image = texture.get<engine::assets::ImageData>(); // width, height, version, rgba, sampler, light
```

- **One entity per path.** Asset entities are unnamed children of the `assets` root, outside every scene.
  `AssetRegistry::entities` maps `"<type>:<path>"` to the entity, so a mesh and an animation set may share a path.
- **Asset Roles** are relationships tagged `AssetRole`, registered with `RegisterAssetRole<Role>(world)`, exclusive
  unless registered with `RoleTargets::Many` (`PartMaterial`): this module's `Albedo`, `NormalMap`, `OrmMap`,
  `EmissiveMap` and `UseShader`, the render module's `EnvironmentImage` and `UseMesh`, and the animation module's
  `UseAnimationSet`. A role can also be made at runtime from an entity (`RegisterAssetRole(world, role)`):
  `SurfaceTextureRole(world, name)` makes `SurfaceRole::<name>`, one per texture a surface shader declares of its own.
  Prefab instances inherit them, and a renderable reaches its material entity's through
  `RenderWith`. `Use<Role>(user, asset)` adds the pair, or removes the role for an invalid asset.
  A role names its loader once, as `static constexpr auto kLoad = &assets::LoadTexture;`: `UsePath<Role>(user, path)`
  and the script methods load through it. `assets::RegisterAssetRoleForScripts<Role>(world, "Name")` gives a role its
  `Get<Name>` / `Set<Name>` methods on the script `Entity`.
- **Refcount.** Every role's pairs run the same two callbacks (`CountAssetUser` / `ReleaseAssetUser`), which keep
  `AssetUsers::count`; an inherited pair adds no user. Zero adds the `AssetUnused` tag, and `DestroyUnusedAssets`
  destroys the Asset at the start of the next Frame if the count is still zero. A user that takes the path up before then
  keeps it, so swapping one user for another, or reloading a scene, doesn't load the file again. Deleting an Asset
  removes the pairs pointing at it (Flecs' default `OnDeleteTarget: Remove`). An Asset no pair ever targets stays until
  the world ends.
- **A missing file** still gets its Asset, with no data (0 x 0 pixels, empty bounds, no clips), and logs once: the
  path resolves to one entity.
- **An `.hdr` is light, not colors.** Its pixels are floats in `ImageData::light`, up to `kBrightestLight`, and `rgba` is
  empty. Only an `Environment` uses one: a material or UI element that points at it draws untextured, and the Renderer
  logs it once.
- **The sampler is data.** `ImageData::sampler` is `{filter, wrap}` (`TextureSampler`): a file image is
  `Mipmapped` and `Repeat`, a runtime image `Nearest` and `Repeat` unless its maker passes another.
- **The drawing side** is the Renderer, which pulls each Frame's Asset list (`RenderFrame::assets`): it uploads each
  image Asset with its sampler, rewrites one whose `version` moved, uploads afresh one whose size or sampler changed, and
  frees the GPU texture of an Asset that has left the list.

## Runtime Assets

An image or mesh made in code is a **runtime Asset**: no `AssetPath`, not shared, no refcount. Pairs to it come and
go without destroying it; its maker destroys it, which removes every pair pointing at it. It changes by writing its
data and bumping its `version`, never by calling the renderer.

```cpp
// An image, read through a sampler (default: nearest, repeat).
const flecs::entity image = engine::assets::CreateImage(world, 8, 8, std::move(rgba), {.wrap = TextureWrap::Clamp});
material.add<engine::assets::Albedo>(image);
engine::assets::UpdateImage(image, std::move(newPixels)); // same size; bumps ImageData::version

// A mesh: positions and indices fixed for its life; colors and UVs change. Its MeshBounds are the box around the
// positions, so a headless world knows them.
const flecs::entity mesh = engine::assets::CreateMesh(world, {.positions = p, .indices = i, .colors = c, .uvs = uv});
entity.add<engine::render::UseMesh>(mesh);
engine::assets::UpdateMeshUVs(mesh, std::move(newUVs));       // bumps MeshData::version
engine::assets::UpdateMeshColors(mesh, std::move(newColors)); // bumps MeshData::version
engine::assets::UpdateMesh(mesh, std::move(uvs), std::move(colors)); // both, bumping it once

mesh.destruct(); // the maker's job, e.g. in its scene's Unload
```

- **Under the `assets` root** like path Assets, so destroying a scene leaves them: a scene that made one destroys it
  in `Unload` (Sandbox's `TranslucentScene`), a component that made one destroys it when it goes (a tilemap's baked
  grid).
- **Or owned by an entity**: `image.add<OwnedBy>(owner)` destroys the Asset with `owner`. The ones a script makes are
  owned by the entity it made them on (`docs/scripting-api.md`, "Runtime Assets").
- **The drawing side** of a runtime mesh is the Renderer: it uploads the mesh once, rewrites its colors and UVs when
  `version` moves, and frees it once the Asset has left the Frame's Asset list. A new shape is a new
  mesh: destroy the old one.

## Mesh, animation-set and shader Assets

```cpp
// A model's mesh Asset, read by the glTF importer so a headless world knows it all.
const flecs::entity mesh = engine::assets::LoadMesh(world, path);
entity.add<engine::render::UseMesh>(mesh);
const auto& bounds = mesh.get<engine::assets::MeshBounds>(); // min, max in the model's frame
const auto& parts = mesh.get<engine::assets::MeshParts>();   // index range, material Asset and bounds of each part
const auto& data = mesh.get<engine::assets::MeshAsset>();    // streams, indices, optional skin

// The same file's clips: a second Asset, with each clip's name, duration and channels.
entity.add<engine::animation::UseAnimationSet>(engine::assets::LoadAnimationSet(world, path));

// A material's Surface Shader (ADR 0013): one Asset per file, holding its AssetPath and its SurfaceInterface (its entry
// in the shaders.json beside the file; ReadSurfaceInterface reads it again, as each level load does).
material.add<engine::assets::UseShader>(engine::assets::LoadSurfaceShader(world, path));
```

- **How a model file splits** — a mesh Asset and an animation-set Asset, both at the file's path (the registry keys by
  type). Each glTF material a part uses is a material Asset at `<file>#material/<name>` (its index when unnamed),
  holding `assets::Material` (base color, metallic, roughness and emissive factors, normal scale, occlusion strength, `doubleSided`,
  MASK's cutoff), `assets::Translucent` for BLEND, and its maps as
  texture Asset Role pairs: base color as `Albedo`, normal as `NormalMap`, metallic-roughness as `OrmMap`,
  emissive as `EmissiveMap`. An occlusion map apart from the metallic-roughness map is
  ignored, with a warning, and the `OrmMap` is then a copy of the metallic-roughness image with a white red channel (no
  occlusion), at `<file>#image/<index>/metallic_roughness`. Any other image is a texture Asset: an embedded one at
  `<file>#image/<index>`, an external one at its own path, shared with anything else that loads that file. The mesh holds its materials through `PartMaterial`
  pairs and each `MeshPart` names its own, so destroying the mesh lets its materials go, and then their images. Level
  JSON names models as before, and can edit a material Asset in its `"assets"` section (`engine/level/README.md`;
  `FindPathAsset` finds the live one). In a world with no render module there are no material Assets, and every part's
  material is 0.
- **`MeshAsset`** — flat: one set of streams (position, normal, uv0, color0, joints, weights, tangent) shared by every
  part, the indices, and the skin (`MeshSkin`: joint names, parents, inverse binds, rest pose and joint radii) when the
  file has one. An animated file with no skin gets a generated **rigid skin**: an unnamed identity root joint, then one
  joint per animated node and per ancestor of one, named after its node so clips bind to it; each vertex weighs 1.0 on
  its node's nearest jointed ancestor (else the root). Static nodes' transforms are baked in; a skinned node keeps
  glTF's bind space. It lives as long as the
  mesh Asset. `MeshBounds` is the box around it, `MeshParts` its parts: one per triangle list, nodes in file order; strips
  and fans come after. A runtime
  mesh has `MeshData` instead and one part.
- **`AnimationClips`** — each clip's channels name their joint, so a clip drives any rig with matching joint names.
  A clip lasts until its last keyframe. A Surface
  Shader has no CPU data.
- **What the importer takes** — see `gltf_importer.hpp`: what it supports, what it warns about and ignores (morph
  targets, `TEXCOORD_1`, `KHR_texture_transform` and other material extensions), and what fails the load (Draco,
  meshopt, KTX2/basisu, any other required extension). A file that fails still gets its Assets, empty, and logs why once.
  A mirroring node transform swaps each triangle's winding, so faces still point out. Embedded images decode through
  `DecodeImageBytes`.
- **The drawing side** (the Renderer) uploads the `MeshAsset` it finds in the `RenderFrame`, and frees its copy when the
  Asset is gone.

## Sound and music Assets

```cpp
// A sound effect: the (UseSound, sound) pair names the sound Asset its SoundEffect plays.
e.set<engine::audio::SoundEffect>({}).add<engine::audio::UseSound>(engine::assets::LoadSound(world, path));
// A track: the (UseMusic, music) pair names the music Asset its Music streams.
e.set<engine::audio::Music>({.loop = true}).add<engine::audio::UseMusic>(engine::assets::LoadMusic(world, path));
```

- **The Asset holds only its `AssetPath`.** The audio module loads the file when a pair first names the Asset, keeps
  the backend's handle on it (`audio::SoundHandle` / `audio::MusicHandle`, -1 for a failed load, logged once), and
  unloads it with the Asset. `audio::SoundHandleOf(user)` / `MusicHandleOf(user)` read it.
- **A sound and a track of one file are two Assets**, keyed `Sound` and `Music`.
- **A failure lasts as long as its Asset.** Once the last pair on a failed path goes and the Frame ends, the next
  load tries the file again.

## Registered observers

- `ForgetAssetPath` (`OnRemove` of `AssetPath`) — drops a destroyed path Asset from the path map.
- `Count<Role>Users` / `Release<Role>Users` (`OnAdd` / `OnRemove` of `(Role, *)`) — one pair per Asset Role, made by
  `RegisterAssetRole`; the module's own is `PartMaterial`.

## Registered systems

- `DestroyUnusedAssets` (`PreFrame`, immediate) — destroys each path Asset tagged `AssetUnused` that still has no user,
  and takes the tag off one that has. It runs in every scene, paused or not. It runs at the start of the Frame, before
  extraction, because the `RenderFrame` points at each Asset's data until then and is drawn after `world.progress()`.
  The components it points at (`AssetPath`, `ImageData`, `MeshData`, `MeshAsset`, `MeshParts`, `AnimationClips`,
  `SurfaceInterface`, `font::FontMetrics`) are `flecs::Sparse`: adding a tag or another Asset before the draw doesn't
  move them. In a `run()` system, read them with `it.field_at<T>(index, row)`, not `it.field<T>(index)`.
