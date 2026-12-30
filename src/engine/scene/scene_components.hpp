#pragma once

#include <memory>
#include "scene_base.hpp"

namespace engine::scene {

// Wrapper component that holds a SceneBase instance
// Used to attach the actual SceneBase object to an ECS entity
struct SceneComponent {
	std::shared_ptr<SceneBase> instance;
};

// Tag component: marks an entity as the active scene.
struct Active {};

} // namespace engine::scene
