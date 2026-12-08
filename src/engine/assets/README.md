# Asset System

Asset ownership for the engine (ADR 0012). Textures, meshes, animation sets and shaders are **Assets**: entities that
hold their data on the CPU, shared by path and refcounted by the **Asset Role** pairs that point at them. Fonts are
Assets too, owned by the font module (`src/engine/font/`), which makes them with `LoadPathAsset` and `NewRuntimeAsset`.
Sounds and music still go through the older reference-counted `int`-handle registry over the platform's loaders, until
they become Assets too (#217).

## Structure

- **assets_components.hpp** — `AssetPath`, `AssetRole`, `AssetUsers`, the CPU data (`ImageData`, `MeshData`,
  `MeshBounds`, `AnimationClips`, `ShaderSource`), the `AssetType` enum, `RefCountedAsset`, and the `AssetRegistry`
  singleton.
- **assets_module.hpp/cpp** — `AssetModule` (owns the registry and the `assets` root), the Asset API (`LoadTexture`,
  `LoadMesh`, `LoadAnimationSet`, `LoadShader`, `RegisterAssetRole`, `Use`, `UseTexture`, `PathOf`), the runtime Asset
  API (`CreateImage`, `UpdateImage`, `CreateMesh`, `UpdateMeshUVs`, `UpdateMeshColors`), the helpers a module that
  owns an Asset kind builds on (`LoadPathAsset`, `NewRuntimeAsset`) and
  the `int`-handle API (`Acquire` / `Get` / `Release` / `RegisterAlias` / `Find`, `LoadSound` / `LoadMusic`,
  `RegisterPathAsset`).
- **assets.hpp** — Public umbrella header.

## Texture Assets

```cpp
// The texture Asset for a path: made on first use (the file decoded on the CPU), the same entity after that.
const flecs::entity texture = engine::assets::LoadTexture(world, engine::assets::ResolveAsset(world, "textures/x.png"));
material.add<engine::render::Albedo>(texture);

// Or in one call; an empty path removes the role.
engine::assets::UseTexture<engine::render::Albedo>(material, path);

// A headless world knows the real size.
const auto& image = texture.get<engine::assets::ImageData>(); // width, height, version, rgba, sampler
```

- **One entity per path.** Asset entities are unnamed children of the `assets` root, outside every scene.
  `AssetRegistry::entities` maps `"<type>:<path>"` to the entity, so a mesh and an animation set may share a path.
- **Asset Roles** are exclusive relationships tagged `AssetRole`, registered with `RegisterAssetRole<Role>(world)`:
  the render module's `Albedo`, `NormalMap`, `OrmMap`, `EmissiveMap`, `UseMesh` and `UseShader`, and the animation
  module's `UseAnimationSet`. Prefab instances inherit them, and a renderable reaches its material entity's through
  `RenderWith`. `Use<Role>(user, asset)` adds the pair, or removes the role for an invalid asset.
  `scripting::RegisterAssetRoleForScripts` gives a role its `Get<Kind>` / `Set<Kind>` script globals.
- **Refcount.** Every role's pairs run the same two callbacks (`CountAssetUser` / `ReleaseAssetUser`), which keep
  `AssetUsers::count`. A path Asset is destroyed when its count drops to zero; an inherited pair adds no user. Zero
  adds the `AssetUnused` tag, whose observer destroys the Asset only if the count is still zero when the tag lands,
  so a user that takes the path up in the same deferred batch keeps it. Deleting
  an Asset removes the pairs pointing at it (Flecs' default `OnDeleteTarget: Remove`). An Asset no pair ever targets
  stays until the world ends.
- **A missing file** still gets its Asset, with no data (0 x 0 pixels, empty bounds, no clips), and logs once: the
  path resolves to one entity.
- **The sampler is data.** `ImageData::sampler` is `{filter, wrap}` (`platform::TextureSampler`): a file image is
  `Mipmapped` and `Repeat`, a runtime image `Nearest` and `Repeat` unless its maker passes another.
- **The drawing side** (the render module's `SyncTextureCache`, until the Renderer exists) uploads each image Asset
  with its sampler, rewrites one whose `version` moved, uploads afresh one whose size or sampler changed, and frees the
  GPU texture of an Asset that is gone.

## Runtime Assets

An image or mesh made in code is a **runtime Asset**: no `AssetPath`, not shared, no refcount. Pairs to it come and
go without destroying it; its maker destroys it, which removes every pair pointing at it. It changes by writing its
data and bumping its `version`, never by calling the renderer.

```cpp
// An image, read through a sampler (default: nearest, repeat).
const flecs::entity image = engine::assets::CreateImage(world, 8, 8, std::move(rgba), {.wrap = TextureWrap::Clamp});
material.add<engine::render::Albedo>(image);
engine::assets::UpdateImage(image, std::move(newPixels)); // same size; bumps ImageData::version

// A mesh: positions and indices fixed for its life; colors and UVs change. Its MeshBounds are the box around the
// positions, so a headless world knows them.
const flecs::entity mesh = engine::assets::CreateMesh(world, {.positions = p, .indices = i, .colors = c, .uvs = uv});
entity.add<engine::render::UseMesh>(mesh);
engine::assets::UpdateMeshUVs(mesh, std::move(newUVs));       // bumps MeshData::version
engine::assets::UpdateMeshColors(mesh, std::move(newColors)); // bumps MeshData::version

mesh.destruct(); // the maker's job, e.g. in its scene's Unload
```

- **Under the `assets` root** like path Assets, so destroying a scene leaves them: a scene that made one destroys it
  in `Unload` (Sandbox's `TranslucentScene`), a component that made one destroys it when it goes (a tilemap's baked
  grid).
- **The drawing side** of a runtime mesh is the render module's `SyncDynamicMeshCache`: it uploads the mesh once,
  rewrites its colors and UVs when `version` moves, and frees it the Frame after the Asset goes. A new shape is a new
  mesh: destroy the old one.

## Mesh, animation-set and shader Assets

```cpp
// A model's mesh Asset: its local bounds, read with cgltf, so a headless world knows them.
const flecs::entity mesh = engine::assets::LoadMesh(world, path);
entity.add<engine::render::UseMesh>(mesh);
const auto& bounds = mesh.get<engine::assets::MeshBounds>(); // min, max in the model's frame

// The same file's clips: a second Asset, with each clip's name and duration in seconds.
entity.add<engine::animation::UseAnimationSet>(engine::assets::LoadAnimationSet(world, path));

// A shader: one Asset per stage list, its AssetPath "vertex:tilemap.vs;fragment:tilemap.fs".
material.add<engine::render::UseShader>(engine::assets::LoadShader(world, {{.type = "fragment", .path = "cutout.fs"}}));
```

- **CPU data in this phase** — `MeshBounds` comes from the cgltf triangle reader (`platform::LoadGltfGeometry`), with
  the file's node transforms applied. `AnimationClips` comes from `platform::LoadGltfClips`: a clip lasts until its last
  keyframe, which can differ by under a Frame from raylib's whole-frame count. `ShaderSource` is the stage list.
- **The drawing side** still loads a model and its clips by the Asset's path, and compiles a shader from its stage
  files (the render module's `SyncMeshCache`, `SyncAnimationSetCache` and `SyncShaderCache`), and frees them when the
  Asset is gone. The full `MeshAsset` with vertex data is render phase 2's.

## Int-handle assets

```cpp
// Load (or reuse) a sound; the handle is cached and reference-counted.
const int handle = engine::assets::LoadSound(world, assetDir + "/audio/click.wav");

// Bind a stable id to a path for id-based lookup elsewhere.
engine::assets::RegisterAlias(world, "ui_click", engine::assets::AssetType::Sound, clickPath);
const int click = engine::assets::Find(world, "ui_click");

// Drop a reference; the platform resource is freed when the last owner releases it.
engine::assets::Release(world, engine::assets::AssetType::Sound, path);
```

- **Deduplication** — the same `"<type>:<path>"` always resolves to a single platform handle.
- **Reference counting** — `Acquire` / `RegisterAlias` increment; `Release` decrements and unloads through the platform
  when the count hits zero. Handles are never reused, so a freed slot stays a safe no-op.
- **Failures are cached** — a path that fails to load is logged once and recorded in `AssetRegistry::failed`; later
  `Acquire` calls return `-1` without calling the platform or logging. The record lasts for the registry's life unless
  `ClearFailedAssets(world)` is called (hot reload, or a file added while running). `Get` and `Release` treat a failed
  key as never loaded.
- **One platform load per asset** — `Acquire` stores the handle from the first load; later `Acquire`/`Get` return it.
- **Empty paths** return `-1` without touching the registry.

## Registered observers

- `ForgetAssetPath` (`OnRemove` of `AssetPath`) — drops a destroyed path Asset from the path map.
- `DestroyUnusedAsset` (`OnAdd` of `AssetUnused`) — destroys a path Asset still unused when the tag lands.
- `Count<Role>Users` / `Release<Role>Users` (`OnAdd` / `OnRemove` of `(Role, *)`) — one pair per Asset Role, made by
  `RegisterAssetRole`.

No systems.
