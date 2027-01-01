#pragma once

#include <flecs.h>

namespace engine::ecs {

// Tag applied to a *system* that advances the simulation on the fixed Tick (physics forces, the physics step and
// its write-back). The fixed step runs every FixedStep system once per Tick, in phase order, with the fixed dt as
// `it.delta_time()`, zero or more times per Frame (see `engine/fixed_step/README.md`). A FixedStep system never runs
// in a Frame pipeline. Give it the same `.kind(phase)` and mode tag (`ecs::GameScene` / `ecs::MenuScene`) a
// per-Frame system would: the phase orders it within the Tick, the mode tag picks the scenes it runs in. It doesn't
// need `Pausable`: pause stops the whole fixed step.
struct FixedStep {};

// Tag applied to a *system* that samples the outside world (input) once per Frame, before the Frame's Ticks, so every
// Tick and the rest of the Frame see this Frame's sample. It runs in every scene, paused or not, and never in a Frame
// pipeline.
struct FrameSample {};

// Tag applied to a *system* that runs at the start of every Tick, before the scene's fixed-step pipeline and outside
// it, so it runs in every scene and may switch Scene: the new scene's simulation then runs in that same Tick. Use it
// for what hands outside requests to the game. It is not also tagged FixedStep, and never runs in a Frame pipeline.
struct TickStart {};

// Registers the tags that decide which pipelines run a system, and when: FixedStep, FrameSample, TickStart, Pausable,
// GameScene, MenuScene and Paused, and the role tags (role_tags.hpp). Idempotent. The EngineContext calls it before any module; a module that tags its systems and
// may be imported into a bare `flecs::world` calls it first.
void RegisterPipelineTags(const flecs::world& world);

// Starts a Frame pipeline: every system in a phase, in phase order, minus disabled systems and the FixedStep,
// FrameSample and TickStart systems the fixed step runs on its own. A scene doesn't build it by hand: `SceneBase::BuildPipelines` adds the mode filter to this and the fixed-step pipeline:
//
//   BuildPipelines(world, {.excluded_tag = world.id<ecs::MenuScene>(), .pausable = true});
[[nodiscard]] flecs::pipeline_builder<> FramePipeline(const flecs::world& world);

// Starts a fixed-step pipeline: the FixedStep systems only, in phase order, minus disabled systems. `SceneBase::BuildPipelines` adds the same mode filter the Frame pipeline has, so a gameplay-only simulation system
// stays out of a menu scene.
[[nodiscard]] flecs::pipeline_builder<> FixedStepPipeline(const flecs::world& world);

// Starts the Tick start pipeline: the TickStart systems only, in phase order, minus disabled systems.
[[nodiscard]] flecs::pipeline_builder<> TickStartPipeline(const flecs::world& world);

// Starts the Frame sample pipeline: the FrameSample systems only, in phase order, minus disabled systems.
[[nodiscard]] flecs::pipeline_builder<> FrameSamplePipeline(const flecs::world& world);

} // namespace engine::ecs
