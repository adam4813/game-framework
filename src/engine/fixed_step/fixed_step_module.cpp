#include "fixed_step_module.hpp"

#include <flecs.h>

#include "engine/ecs/ecs.hpp"
#include "engine/scene/scene.hpp"
#include "fixed_step_components.hpp"
#include "fixed_step_pipelines.hpp"

namespace engine::fixed_step {

FixedStepModule::FixedStepModule(const flecs::world& world) {
	ecs::RegisterPipelineTags(world);
	world.component<scene::SceneComponent>(); // the active_scene query below names these two
	world.component<scene::Active>();
	world.component<FixedStepPipelines>();

	world.component<FixedStepConfig>()
		.member(&FixedStepConfig::tick_rate, "tick_rate")
		.member(&FixedStepConfig::max_catch_up_ticks, "max_catch_up_ticks")
		.member(&FixedStepConfig::run_while_paused, "run_while_paused");
	world.component<FixedStepState>()
		.member(&FixedStepState::tick, "tick")
		.member(&FixedStepState::accumulator, "accumulator")
		.member(&FixedStepState::alpha, "alpha");

	world.set<FixedStepConfig>({});
	world.set<FixedStepState>({});
	world.set<FixedStepPipelines>({
		.sample = ecs::FrameSamplePipeline(world).build(),
		.tick_start = ecs::TickStartPipeline(world).build(),
		.fallback = ecs::FixedStepPipeline(world).build(),
		.active_scene = world.query_builder<const scene::SceneComponent>().with<scene::Active>().build(),
	});

	// A world with no active scene runs its default pipeline, which must leave out what the fixed step runs on its own.
	world.set_pipeline(ecs::FramePipeline(world).build());
}

} // namespace engine::fixed_step
