# Asset System

Asset ownership for the engine (ADR 0012). Textures are **Assets**: entities that hold their data on the CPU, shared by
path and refcounted by the **Asset Role** pairs that point at them. Sounds, music, meshes and animation sets still go
through the older reference-counted `int`-handle registry over the platform's loaders, until they become Assets too.

## Structure

- **assets_components.hpp** — `AssetPath`, `AssetRole`, `AssetUsers`, `ImageData`, the `AssetType` enum,
  `RefCountedAsset`, and the `AssetRegistry` singleton.
- **assets_module.hpp/cpp** — `AssetModule` (owns the registry and the `assets` root), the texture Asset API
  (`LoadTexture`, `CreateImage`, `RegisterAssetRole`, `UseTexture`) and the `int`-handle API (`Acquire` / `Get` /
  `Release` / `RegisterAlias` / `Find`, `LoadSound` / `LoadMusic` / `LoadMesh`, `RegisterPathAsset`).
- **assets.hpp** — Public umbrella header.

## Texture Assets

```cpp
// The texture Asset for a path: made on first use (the file decoded on the CPU), the same entity after that.
const flecs::entity texture = engine::assets::LoadTexture(world, engine::assets::ResolveAsset(world, "textures/x.png"));
material.add<engine::render::Albedo>(texture);

// Or in one call; an empty path removes the role.
engine::assets::UseTexture<engine::render::Albedo>(material, path);

// A headless world knows the real size.
const auto& image = texture.get<engine::assets::ImageData>(); // width, height, version, rgba

// A runtime image: no path, not shared, destroyed by its maker.
const flecs::entity runtime = engine::assets::CreateImage(world, 8, 8, std::move(rgba));
```

- **One entity per path.** Asset entities are unnamed children of the `assets` root, outside every scene.
  `AssetRegistry::entities` maps `"<type>:<path>"` to the entity, so a texture and a mesh may share a path.
- **Asset Roles** are exclusive relationships tagged `AssetRole`, registered with `RegisterAssetRole<Role>(world)`:
  the render module's `Albedo`, `NormalMap`, `OrmMap` and `EmissiveMap`. Prefab instances inherit them, and a
  renderable reaches its material entity's through `RenderWith`.
- **Refcount.** Every role's pairs run the same two callbacks (`CountAssetUser` / `ReleaseAssetUser`), which keep
  `AssetUsers::count`. A path Asset is destroyed when its count drops to zero; an inherited pair adds no user. Zero
  adds the `AssetUnused` tag, whose observer destroys the Asset only if the count is still zero when the tag lands,
  so a user that takes the path up in the same deferred batch keeps it. Deleting
  an Asset removes the pairs pointing at it (Flecs' default `OnDeleteTarget: Remove`). An Asset no pair ever targets
  stays until the world ends.
- **A missing file** still gets its Asset, with no pixels (0 x 0), and logs once: the path resolves to one entity and
  draws untextured.
- **Runtime images** (`CreateImage`) have no `AssetPath` and no refcount: their maker destroys them. Change one by
  writing `ImageData::rgba` and bumping `version`.
- **The drawing side** (the render module's `SyncTextureCache`, until the Renderer exists) uploads each image Asset,
  rewrites one whose `version` moved, and frees the GPU texture of an Asset that is gone. Until the image carries its
  sampler as data (#216, ADR 0012's filter and wrap), a file image uploads mipmapped and bilinear and a runtime image
  nearest.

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
