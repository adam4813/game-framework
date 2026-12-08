# Render migration guide

Every game-facing change made by render phases 1 to 4 (spec #148), in old-to-new form. A game that left the build
(`games/<name>/OUT_OF_BUILD.md`) migrates once, after phase 4, by working through this page, then deletes its marker.
This page is deleted once the last game is back in the build.

## Adding an entry

An engine PR that breaks a game-facing API adds its entries here, in the same PR, so they are reviewed with the change.

- Put each entry under the section for its kind. A change that touches two kinds (a component and its JSON field, say)
  gets an entry in each.
- Give the old form, the new form, and the PR. Add a line of notes when the change isn't one-for-one: a default that
  moved, a behavior that differs, a step the game must add.
- Name the games known to use the old form, so each game can find its own work.

```markdown
### `OldName` → `NewName` (#NNN)

Old: `the call, component, field, shader or path as games write it today`
New: `what they write instead`
Used by: Crabnado, Farm.

Notes, only when the swap isn't one-for-one.
```

## Calls

Engine functions and `Platform` methods a game calls.

### `Platform::SetOcclusionFade` → removed (#232)

Old: `platform.SetOcclusionFade(platform::OcclusionFadeParams{...})`, and `DrawMaterial::fade_transparent`
New: nothing. The old occluder fade is deleted; a new one comes after phase 4.
Used by: none outside the engine.

Farm's own occluder code (`occluder_fade.hpp`, `FarmWorldScene::RebuildObjectMeshes`) never called it: it moves the
objects in front of the player into a second `DynamicMesh` tagged `render::Translucent`, with `kOccluderAlpha` baked
into the vertex alpha. That keeps working unchanged, since vertex alpha is plain opacity in every engine shader.

## Components

Components, singletons and tags a game adds, sets or queries.

### `OcclusionFade`, `TransparentPass` → removed (#232)

Old: `world.set<render::OcclusionFade>({...})` and `.add<render::TransparentPass>()` on a cutout `DynamicMesh`
New: `.add<render::Translucent>()` with the opacity in the vertex alpha or `Material.color`, for an object that is
always see-through. There is no screen-space hole or ghost draw any more.
Used by: Sandbox (`TranslucentScene`'s wall, migrated in #232).

## JSON fields

Level, scene, prefab and config fields in a game's `assets/`.

## Shaders

Shader files, their uniforms, and the inputs the engine binds.

### `cutout.fs` fade uniforms and the vertex-alpha "fadeable" flag → plain opacity (#232)

Old: `cutout.fs` declared `fadeFocus`, `fadeScreenPos`, `fadeRadius`, `fadeStrength` and `fadePass`, and read the
vertex alpha as a "fadeable" flag (1 = may fade) instead of as opacity
New: `cutout.fs` discards texels whose texture alpha is below 0.5 and draws `texel * vertex color * colDiffuse`. The
vertex alpha is plain opacity, and the engine binds no fade uniforms.
Used by: Sandbox.

A mesh that baked a vertex alpha of 1 as the flag draws as before. One that baked 0 for "never fades" now draws
invisible: bake 1. `cutout.fs` also multiplies in `colDiffuse` now, so `Material.color` tints a cutout mesh where it
was ignored before: keep it white for the old look.

### Farm's `upright.fs` fade → the engine `cutout.fs`, optional (#232)

Old: `"path": "upright.fs"` in `farm_world_map.level.json`'s `ObjectSheet`, a game shader that alpha-tests the texture
and multiplies the vertex alpha in as opacity, so the occluder mesh fades. It never used the engine's fade uniforms,
so it keeps working unchanged.
New: `"path": "cutout.fs"` can replace it, since it now does the same; then delete
`games/farm/assets/shaders/upright.fs`.
Used by: Farm.

Material data (#220) later takes the shader name out of the level JSON as well, with its own entry.

## Asset paths

Where engine-provided or game assets now live, and how they are named.
