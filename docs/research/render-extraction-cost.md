# Research: What extracting an unculled draw list costs

**Question.** What does it cost to extract every draw each Frame, unculled, at 5,200 and 20,000 entities? ADR 0010's seam
assumes it is cheap.

**Date:** 2026-11-25, before the seam was built. The numbers are from a prototype of the design, not from the extraction
that shipped, so use them for proportions and for what decides the cost. `src/engine/render/README.md` describes the
code as it is now.

**Answer.** Extracting every draw is cheap, except when most entities are alone in their table: 0.10 ms at 5,200 and
0.41 ms at 20,000 on one thread. With each of 20,000 entities in its own table it is 3 ms, where `TransformPropagation`,
which the engine already pays for, costs 3.2 ms. **Table count decides the cost, not entity count.**

## Setup

Ryzen 9 5950X (16 cores, 32 threads), Windows 11, Release (clang, `-O3`), from `main` at `2af9cdf`. A real engine world and
`TransformPropagation`; cubes only, headless. 300 frames per run (60 cold), three passes over the matrix. Figures are the
median of the three run medians. No frame in a game was measured.

The bench, its raw results and the spread of the runs are commit `8b16a1d` on the throwaway branch `spike/extraction`.

- **`mixed`**: 40% flat with six shared materials, 20% flat inline `Material`, 40% four to a moving parent. 527 tables at
  5,200 and 2,007 at 20,000.
- **`worst`**: four to a moving parent, each child with its own material, so every item is alone in its table.
- Five other scenes (flat inline, flat shared, grouped, inherited material, chains four deep) lie in between.

## One thread

| Step, ms | mixed 5,200 | mixed 20,000 | worst 20,000 |
|---|---|---|---|
| `TransformPropagation` | 0.41 | 1.70 | 3.20 |
| `RenderCubes` before the seam (culled, one view) | 0.25 | 0.60 | 8.80 |
| **Extract all, material resolved per table** | **0.10** | **0.41** | **2.99** |
| Extract all, material resolved per entity | 0.38 | 1.78 | 5.90 |
| Cull and batch, one view | 0.10 | 0.25 | 0.25 |
| Cull and batch, six views | 0.54 | 1.54 | 1.61 |
| of that, the sphere tests | 0.31 | 1.13 | 1.13 |
| Write instance data, six views | 0.03 | 0.08 | 0.09 |
| Compare with last Frame's draws, nothing moved: `std::unordered_map` | 0.11 | 1.16 | 1.16 |
| same, open addressing | 0.07 | 0.46 | 0.46 |
| same, trying last Frame's slot for this list position first | 0.03 | 0.21 | 0.20 |
| same, everything moved | 0.04 | 0.26 | 0.25 |
| **Extract + six views + instances + compare** | **0.70** | **2.24** | **4.9** |

The six views are a 60 degree camera, four orthographic cascades (10 to 150 m half extent) and one spot light. At 20,000
they saw about 2,700, 140, 780, 4,300, 13,600 and 120 items. A `DrawItem` was 120 bytes, so 20,000 were 2.4 MB.

- **Sorting 8-byte keys** instead of copying whole commands gained little: 0.48 against 0.54 ms, and 1.44 against 1.54.
- **Cold caches** (96 MB walked between steps; mixed 5,200, mixed 20,000, worst 20,000): extract 0.21 / 0.76 / 3.86 ms,
  six views 0.58 / 1.60 / 1.64, compare 0.10 / 0.34 / 0.35.
- **Wasm under Node 24** (one thread, no SIMD, not a browser; same columns): extract 0.09 / 0.37 / 2.5 ms, six views
  0.69 / 1.93 / 1.94, compare 0.07 / 0.28 / 0.27, propagation 0.50 / 1.98 / 3.4.

## Threads

Extraction gains little from threads. Culling gains most, as one job per view: at four workers six views went from 0.48 to
0.21 ms (5,200) and from 1.45 to 0.60 ms (20,000). Eight or sixteen workers were no better, since the largest cascade is
one job.

- A `multi_threaded` Flecs system splits **each table** across workers, so tables smaller than the worker count go to the
  first workers. In `worst` one worker got all 20,000 items, and four workers were slower than one (3.68 against
  2.99 ms). Mixed 20,000 went from 0.41 to 0.30 ms, and mixed 5,200 gained nothing. 20,000 items in one table went from
  0.16 to 0.07 ms.
- Gathering table slices on the main thread and splitting them by item count does better: 0.29 ms (mixed 20,000) and
  2.25 ms (worst) at four workers. Walking the tables is the remaining cost.
- Waking and joining workers costs about 0.02 ms at four and 0.08 to 0.10 at sixteen. Joining per-thread lists costs 0.10
  to 0.15 ms at 20,000.
- `TransformPropagation` isn't `multi_threaded`, and its cascade order rules out just marking it so.
- Jolt's threads don't compete with extraction while `PhysicsStep` blocks the main thread. With 2,000 colliding bodies
  stepped before each Frame, extraction kept its time.

## `Hidden`

A cached `.without<Hidden>().self().up(ChildOf)` query costs nothing while nothing toggles, but a toggle rematches it on
the next run. One parent was toggled per Frame; several at once weren't tried.

| ms | mixed 5,200 | mixed 20,000 | worst 20,000 |
|---|---|---|---|
| Cached query, once per toggle | 0.6 | 3.1 | 22 |
| Toggling an unrelated tag, for comparison | about 0.1 | about 0.4 | about 3 |
| Uncached query, every Frame | 0.33 | 1.6 | 14 |
| Walking `ChildOf` by hand once per table, every Frame | 0.14 | 0.56 | 7.8 |

## What follows

- Resolve materials per table, not per entity.
- Keep the list in one array in query order: the fast compare relies on it.
- Don't build on Flecs' table splitting.
- Cull with one job per view rather than splitting items.
- If extraction ever hurts, the lever is fewer tables (`ChildOf` makes one per parent), not threads.

## Not checked

Real browsers, Linux, other primitives, several systems filling one list, skinned or translucent items, materials with
textures, SIMD or a BVH for culling, and any GPU cost.
