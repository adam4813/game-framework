#include "scene_base.hpp"

#include "engine/ecs/pausable.hpp"
#include "engine/ecs/pipelines.hpp"
#include "scene_components.hpp"

namespace engine::scene {

void SceneBase::InitializePipeline(const flecs::world& world) {
	BuildPipelines(world, {.excluded_tag = world.id<ecs::MenuScene>(), .pausable = true});
}

void SceneBase::BuildPipelines(const flecs::world& world, const PipelineOptions& options) {
	pipeline_ = ecs::FramePipeline(world).without(options.excluded_tag).build();
	fixedStepPipeline_ = ecs::FixedStepPipeline(world).without(options.excluded_tag).build();
	pausedPipeline_ = flecs::entity();
	if (options.pausable) {
		pausedPipeline_ = ecs::FramePipeline(world).without(options.excluded_tag).without<ecs::Pausable>().build();
	}
}

} // namespace engine::scene
