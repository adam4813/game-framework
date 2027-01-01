#include "pipelines.hpp"

#include "pausable.hpp"
#include "role_tags.hpp"
#include "scene_tags.hpp"

namespace engine::ecs {

namespace {

// The terms Flecs' own default pipeline uses: systems in a phase, sorted by phase dependency, skipping a system
// whose phase or parent is disabled. A system that doesn't fit the running role is skipped too.
flecs::pipeline_builder<> PhasedSystems(const flecs::world& world) {
	RegisterPipelineTags(world);
	// clang-format off
	return world.pipeline()
		.with(flecs::System)
		.without<OutOfRole>()
		.with(flecs::Phase).cascade(flecs::DependsOn)
		.without(flecs::Disabled).up(flecs::DependsOn)
		.without(flecs::Disabled).up(flecs::ChildOf);
	// clang-format on
}

} // namespace

void RegisterPipelineTags(const flecs::world& world) {
	world.component<FixedStep>();
	world.component<FrameSample>();
	world.component<TickStart>();
	world.component<Pausable>();
	world.component<GameScene>();
	world.component<MenuScene>();
	world.component<Paused>();
	// Not a pipeline tag, but registered here so that every world with scenes or levels has it.
	world.component<LevelEntity>().add(flecs::OnInstantiate, flecs::DontInherit);
	RegisterRoleTags(world);
}

flecs::pipeline_builder<> FramePipeline(const flecs::world& world) {
	auto builder = PhasedSystems(world);
	builder.without<FixedStep>().without<FrameSample>().without<TickStart>();
	return builder;
}

flecs::pipeline_builder<> FixedStepPipeline(const flecs::world& world) {
	auto builder = PhasedSystems(world);
	builder.with<FixedStep>();
	return builder;
}

flecs::pipeline_builder<> TickStartPipeline(const flecs::world& world) {
	auto builder = PhasedSystems(world);
	builder.with<TickStart>();
	return builder;
}

flecs::pipeline_builder<> FrameSamplePipeline(const flecs::world& world) {
	auto builder = PhasedSystems(world);
	builder.with<FrameSample>();
	return builder;
}

} // namespace engine::ecs
