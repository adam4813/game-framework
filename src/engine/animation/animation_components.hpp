#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/assets/assets.hpp"

namespace engine::animation {

// Asset Role (ADR 0012): `entity.add<UseAnimationSet>(assets::LoadAnimationSet(world, path))` points an entity at the
// animation-set Asset of a model file, which holds its clips' names and durations (assets::AnimationClips). Exclusive,
// inherited by prefab instances, and counted as one user of the Asset. Beside a render::UseMesh pair the entity draws
// as a skinned model. This is the skeletal Animation Kind. Level JSON: "skeletal_animation_set": {"path": ...}.
struct UseAnimationSet {
	static constexpr auto kLoad = &assets::LoadAnimationSet;
};

// Playback state for one animated entity. Kind-agnostic: it knows nothing of meshes, so a sprite or spline
// kind can reuse it. `clip` is a name (empty means the first clip); a kind's binding system resolves it to
// `clip_index` and `clip_duration`. `time` and `clip_duration` are seconds. `clip_index == -1` means no kind
// has bound the player yet.
struct AnimationPlayer {
	std::string clip;
	int clip_index{-1};
	float clip_duration{0.0F};
	float time{0.0F};
	float speed{1.0F};
	bool loop{true};
	bool playing{true};
};

// Marks a player that AdvanceAnimation already warned is unbound, so the warning fires once per entity.
struct UnboundAnimationWarned {};

// A sphere in a model's own frame (before the entity's WorldTransform).
struct PoseBounds {
	glm::vec3 center{0.0F};
	float radius{0.0F}; // 0: empty
};

// What a pose is sampled from: the mesh Asset whose skin it poses, the animation-set Asset and clip index (0 and -1
// for the rest pose) and the time in seconds.
struct PoseKey {
	flecs::entity_t mesh{0};
	flecs::entity_t set{0};
	int clip{-1};
	float time{0.0F};

	bool operator==(const PoseKey&) const = default;
};

// A skinned model's pose on the CPU, kept on the entity that draws the model. The render module's PoseSkeletons
// system writes it once per Frame at most, and only when the AnimationPlayer's time, clip or animation set changed;
// without a bound player it holds the skin's rest pose, sampled once. Extraction copies it into the RenderFrame.
// - `joints`: each skin joint's model-space matrix, in the skin's joint order (the inverse binds aren't applied).
// - `version`: bumped on each sample (0 means never sampled), so the Renderer re-skins only a changed pose.
// - `bounds`: the sphere around the posed joint spheres, which every skinned vertex stays inside.
// The rest is the sampler's bookkeeping: the key it last sampled at and the bound clip's joint per channel.
struct SkeletonPose {
	std::vector<glm::mat4> joints;
	uint32_t version{0};
	PoseBounds bounds{};
	PoseKey sampled{};
	std::vector<int> channel_joints; // the bound clip's skin joint per channel, -1 when it names none
	std::vector<int> order;          // the skin's joints, parents first
};

} // namespace engine::animation
