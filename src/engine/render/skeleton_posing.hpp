#pragma once

#include <flecs.h>

namespace engine::render {

// Registers the skeletal Animation Kind's posing (spec #149, section 7), at OnUpdate after the animation module's
// AdvanceAnimation (AnimationModule is imported first, and a phase runs its systems in registration order). Neither
// is Pausable: a paused player's time doesn't move, so its pose isn't sampled again and costs nothing.
// - AttachSkeletonPoses gives animation::SkeletonPose to each entity drawing (UseMesh) a mesh Asset with a skin.
// - PoseSkeletons samples each SkeletonPose through animation::UpdateSkeletonPose: the AnimationPlayer's bound clip at
//   its time, or the skin's rest pose for an entity with no bound player. A clip's channels that name no joint of
//   the skin are logged once per binding. A SkeletonPose whose mesh lost its skin is removed.
// They live here, not in the animation module, because UseMesh is the render module's Asset Role.
void RegisterSkeletonPosing(const flecs::world& world);

} // namespace engine::render
