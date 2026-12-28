#pragma once

#include <span>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "animation_components.hpp"
#include "engine/assets/assets.hpp"

// The skeletal Animation Kind's sampler, on the CPU: a clip's channels at one time, the joints' local transforms built
// from them, and those carried up the parents into model space. Pure functions over the CPU data a model file's Assets
// hold (assets::MeshSkin, assets::AnimationClip), so the posing system and the GTests share them.
namespace engine::animation {

/// `channel`'s value at `time` seconds: xyz for translation and scale, a quaternion in xyzw for rotation. Before the
/// first keyframe it holds the first value, after the last the last. Step holds each keyframe's value until the next;
/// Linear interpolates (spherically for rotation); CubicSpline evaluates glTF's Hermite spline from each keyframe's
/// value and tangents. A rotation comes back normalized. A channel with no keyframes gives (0, 0, 0, 1).
[[nodiscard]] glm::vec4 SampleChannel(const assets::AnimationChannel& channel, float time);

/// The skin joint each of `clip`'s channels drives, by name: one entry per channel, -1 for a channel naming no joint
/// (or naming none). Unnamed joints match nothing. Each name that matched no joint is appended to `unmatched` once.
[[nodiscard]] std::vector<int>
BindChannels(const assets::MeshSkin& skin, const assets::AnimationClip& clip, std::vector<std::string>& unmatched);

/// `skin`'s joint indices with every parent before its children. A joint whose parent index is out of range counts as a
/// root. The parents must form a forest, as the importer reads them from glTF's node tree; on a cycle the order still
/// lists every joint once, but one joint of the cycle comes before its parent.
[[nodiscard]] std::vector<int> ParentFirstOrder(const assets::MeshSkin& skin);

/// Writes each joint's model-space matrix into `joints` (resized to the joint count): its rest transform with the
/// channels of `clip` that `channel_joints` (BindChannels) maps to it applied at `time`, carried up its parents in
/// `order` (ParentFirstOrder). A null `clip` gives the rest pose. Joints no channel drives keep their rest transform.
void PoseJoints(
	const assets::MeshSkin& skin,
	const assets::AnimationClip* clip,
	std::span<const int> channel_joints,
	std::span<const int> order,
	float time,
	std::vector<glm::mat4>& joints
);

/// The sphere around every posed joint sphere: joint j's sphere is centered on its model-space origin with
/// `skin.joint_radii[j]` scaled by the joint's largest axis scale. Joints with radius 0 (no vertex follows them) are
/// left out; with none left the bounds are empty (radius 0). Every skinned vertex stays inside: it is a weighted mean
/// of points inside its joints' spheres.
[[nodiscard]] PoseBounds PosedBounds(const assets::MeshSkin& skin, std::span<const glm::mat4> joints);

/// Brings `pose` to `key`: resamples (joints, bounds, a bumped version) only when it was never sampled or `key`
/// differs from the one it was last sampled at, and rebinds the channels only when the mesh, set or clip changed.
/// `clip` is the clip `key` names, or null for the rest pose. Returns true when it sampled; names of channels that
/// matched no joint on a rebind are appended to `unmatched`.
bool UpdateSkeletonPose(
	SkeletonPose& pose,
	const PoseKey& key,
	const assets::MeshSkin& skin,
	const assets::AnimationClip* clip,
	std::vector<std::string>& unmatched
);

} // namespace engine::animation
