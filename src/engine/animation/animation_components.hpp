#pragma once

#include <string>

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

} // namespace engine::animation
