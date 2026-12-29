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
| `assets::ResolveAsset` | `core::ResolveAsset` | `engine/core/core.hpp` |
| `scripting::RegisterAssetRoleForScripts` | `assets::RegisterAssetRoleForScripts` | `engine/assets/assets.hpp` |
| `engine::ecs::InitializeRemoteAPI`, `RestPortEnv`, `kRestPortEnv`, `kRestApiEnabled` | the same names in `engine::` | `engine/app/flecs_remote.hpp` (was `engine/ecs/`) |

A game that includes `engine/engine.hpp` needs no include change, except for `flecs_remote.hpp`, which it doesn't cover.
A game started with `RunApp` doesn't call `InitializeRemoteAPI` itself.

### Flecs paths

Full component paths, as the Remote API, `tools/flecs-api.js` and saved Explorer queries use them.

| Old | New |
|-----|-----|
| `engine.window.WindowModule.AssetRoot` | `engine.core.CoreModule.AssetRoot` |
