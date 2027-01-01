# ECS Module

Engine-wide ECS vocabulary shared by every module. It holds no Flecs module class of its own and includes no other
engine folder.

## Structure

- **ecs_types.hpp** — The engine's custom pipeline phases, `OnUI` (pushing 2D overlays), `OnUIFlush` (drawing the 2D
  list) and `OnDebugUI` (the debug UI).
- **pausable.hpp** — The `Pausable` system tag that paused pipelines filter out (ADR 0004).
- **pipelines.hpp / .cpp** — The `FixedStep`, `FrameSample` and `TickStart` system tags and the pipeline builders scenes start
  from: `FramePipeline` (every phased system but those three), `FixedStepPipeline`, `FrameSamplePipeline` and
  `TickStartPipeline`. The fixed
  step that runs them is `engine/fixed_step/` (ADR 0008).
- **role_tags.hpp / .cpp** — The `ServerOnly` and `RemoteClientOnly` system tags and `SetRunningRole`. A system
  that doesn't fit the running role gets `OutOfRole`, which every pipeline above skips. Until told otherwise a world
  is a Server, so `ServerOnly` systems run and `RemoteClientOnly` ones don't. Flecs' own default pipeline (a bare
  `flecs::world` driven by `progress()`) doesn't skip them. Observers aren't in a pipeline: one that depends on the
  role checks it (`engine/networking/README.md`).
- **scene_tags.hpp** — The `GameScene` and `MenuScene` system tags, `Paused`, and `LevelEntity`, the tag on entities
  that are part of the Level rather than spawned during play (`engine/level/README.md`). Only the networking module
  registers it.
- **singletons.hpp** — Global run state singletons, such as the deterministic `RngState`.
- **world_logger.hpp / .cpp** — The `WorldLogger` singleton, `SetWorldLogger` and the `Log` accessor: a world's
  own named logger on the default logger's sinks.
- **opaque_containers.hpp** — `RegisterVector` / `RegisterDeque` / `RegisterList` (read and write) and `RegisterSet` /
  `RegisterMap` (read-only) reflect a std container as a Flecs vector so a component can hold one. The module
  that owns the component registers each container it holds, after the element type. Name a container type in one
  `.cpp` only: Flecs' per-type name buffers overflow on GCC when two units spell the type differently (see the
  header). `std::queue`, `std::vector<bool>` and the unordered containers are not supported.
- **ecs.hpp** — Index header for the vocabulary.

## World logger

```cpp
#include "engine/ecs/world_logger.hpp"

// After the game sets spdlog's default logger (its sinks and pattern), name each world.
engine::ecs::SetWorldLogger(client_world, "client");
engine::ecs::SetWorldLogger(server_world, "server");

// Code holding a world, a system included (pass it.stage()), logs through that world's logger.
engine::ecs::Log(world).info("Player {} joined", id);
// [2026-11-12 22:07:06.511] [server] [info] Player 3 joined
```

- **Shared sinks.** A world's logger writes to the default logger's sinks, so both worlds' lines land interleaved, in
  order, in the same console and file. It takes the default logger's level and flush level when it is set.
- **The name shows through the sinks' pattern** (`%n`, in spdlog's default pattern). Sinks own the formatting and are
  shared with the default logger, so set a pattern on the default logger, never on a world's logger.
- **No world in reach, no change.** `Log` returns the default logger for a world without one, and code with no
  world keeps calling `spdlog::info`. Flecs' own messages, routed through the game's `os_api.log_` handler, stay
  unlabeled.
- **Registration.** EngineContext registers `WorldLogger`, so `Log` is safe in a multi-threaded system. A bare
  `flecs::world` registers it first with `world.component<WorldLogger>()`.
