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

## Components

Components, singletons and tags a game adds, sets or queries.

## JSON fields

Level, scene, prefab and config fields in a game's `assets/`.

## Shaders

Shader files, their uniforms, and the inputs the engine binds.

## Asset paths

Where engine-provided or game assets now live, and how they are named.
