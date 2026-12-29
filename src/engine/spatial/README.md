# Spatial Module

Manages entity position, rotation, and scale in local and world space.

## Structure

| File                      | Purpose                                                      |
|---------------------------|--------------------------------------------------------------|
| `spatial_components.hpp`  | Transform and WorldTransform components, and the WorldTransformOwned tag. |
| `spatial_module.hpp`      | Module class declaration.                                    |
| `spatial_module.cpp`      | Component reflection, transform propagation, level loaders.  |
| `uniform_grid_2d.hpp/cpp` | `UniformGrid2D`, an ECS-free 2D proximity index.             |
| `spatial.hpp`             | Public umbrella header.                                      |

## Usage

```cpp
#include "engine/engine.hpp"

// Author Transform (local space) — WorldTransform is derived automatically
entity.set<Transform>({
  .position = {0, 1, 0},
  .rotation = {0, 0, 0},
  .scale = {1, 1, 1}
});

// Query world-space transforms for rendering, physics, or culling
world.system<const WorldTransform>()
  .each([](const WorldTransform& wt) {
    // Use wt.position, wt.orientation (glm::quat), wt.scale, wt.matrix
  });
```

## Registered Systems

**TransformPropagation** (PreStore, GameScene)
- Cascades Transform changes to WorldTransform for parented and root entities.
- Respects parent matrix when computing world-space values.
- Not Pausable: it runs while the scene is paused, so a non-Pausable mover (a DialogTween cut-scene) that writes Transform in place still shows, with its children. Pausable systems move nothing while paused.
- Skips entities tagged `WorldTransformOwned`: another module writes their WorldTransform. The physics module tags every
  `RigidBody`, and takes the tag off with it. A module that moves entities itself does the same; this one names none.

**TransformSeedWorldTransform** (OnSet observer)
- Fires every time Transform is set (OnSet, so an undeferred set never seeds from a default Transform).
- Sets WorldTransform from Transform composed with the parent's WorldTransform, then re-seeds each child that has a Transform (parent first), so the whole subtree is right before the first frame.
- A descendant whose composed WorldTransform hasn't changed is skipped with its subtree, so setting a parent's Transform to the value it already has costs no per-descendant set or body push. The entity whose Transform was set is always set, so the set still teleports its body.
- Guarantee: an entity spawned from a system, in any component order and with children created before or after its Transform, has composed WorldTransforms on itself and each child as soon as the deferred merge completes, before any PreStore system runs, paused or not.
- The only Transform -> WorldTransform path for rigid bodies; the physics module moves the body on that set.

## UniformGrid2D

A plain class (no ECS) answering "what is near this point" for hundreds of circles (crowds, projectiles, pickups)
without comparing every pair. The game owns one, usually in a singleton, and owns the system that refills it each
frame. The module registers no system for it.

```cpp
engine::spatial::UniformGrid2D grid;
grid.Resize(/*cellSize*/ 2.0F, /*halfExtent*/ 40.0F); // covers [-40, 40] on both axes

// Each frame, in a game system:
grid.Clear();
world.each([&](flecs::entity e, const Pos& p, const Body& b) { grid.Add(e.id(), {p.x, p.z}, b.radius); });
grid.Rebuild(); // counting sort; buffers keep their capacity, so no allocation after warm-up

grid.ForEachNear(point, range, [&](const engine::spatial::GridEntry& entry) {
  // A candidate: check the exact distance yourself.
});
```

- Positions outside the extent clamp to the edge cells, so they are still found and never index out of range.
- `ForEachNear` widens its search by the largest radius in the grid (`MaxRadius()`), so a large entry whose center is
  in a farther cell is still reached. It returns candidates (a superset of the true overlaps), never a duplicate.
- Pick `cellSize` near the typical query range. 2D only; the physics broad phase is separate.
