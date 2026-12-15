#include "skeleton_sampler.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

namespace engine::animation {

namespace {

glm::quat ToQuat(const glm::vec4& xyzw) { return {xyzw.w, xyzw.x, xyzw.y, xyzw.z}; }

glm::vec4 ToXyzw(const glm::quat& q) { return {q.x, q.y, q.z, q.w}; }

// A CubicSpline channel stores (in-tangent, value, out-tangent) per keyframe.
constexpr size_t kSplineStride = 3;

// Keyframe `k`'s value: the middle of its three for a CubicSpline channel.
glm::vec4 KeyValue(const assets::AnimationChannel& channel, const size_t k) {
	if (channel.interpolation == assets::Interpolation::CubicSpline) {
		const size_t at = (k * kSplineStride) + 1;
		return at < channel.values.size() ? channel.values[at] : glm::vec4{0.0F, 0.0F, 0.0F, 1.0F};
	}
	return k < channel.values.size() ? channel.values[k] : glm::vec4{0.0F, 0.0F, 0.0F, 1.0F};
}

// glTF's cubic Hermite spline between keyframes k and k + 1, `u` of the way there, `gap` seconds apart.
glm::vec4 Spline(const assets::AnimationChannel& channel, const size_t k, const float u, const float gap) {
	const size_t from = k * kSplineStride;
	const size_t to = (k + 1) * kSplineStride;
	if (to + 1 >= channel.values.size()) return KeyValue(channel, k);
	const float u2 = u * u;
	const float u3 = u2 * u;
	const glm::vec4 out_tangent = channel.values[from + 2] * gap;
	const glm::vec4 in_tangent = channel.values[to] * gap;
	return ((2.0F * u3 - 3.0F * u2 + 1.0F) * channel.values[from + 1])
		   + ((u3 - 2.0F * u2 + u) * out_tangent)
		   + ((-2.0F * u3 + 3.0F * u2) * channel.values[to + 1])
		   + ((u3 - u2) * in_tangent);
}

glm::mat4 LocalMatrix(const assets::JointTransform& t) {
	return glm::translate(glm::mat4{1.0F}, t.translation)
		   * glm::mat4_cast(t.rotation)
		   * glm::scale(glm::mat4{1.0F}, t.scale);
}

void Apply(const assets::AnimationChannel& channel, const glm::vec4 value, assets::JointTransform& joint) {
	switch (channel.path) {
	case assets::ChannelPath::Translation: joint.translation = glm::vec3(value); break;
	case assets::ChannelPath::Rotation: joint.rotation = ToQuat(value); break;
	case assets::ChannelPath::Scale: joint.scale = glm::vec3(value); break;
	}
}

// The largest per-axis scale of `m`: the length of its longest basis column.
float MaxAxisScale(const glm::mat4& m) {
	return std::max({glm::length(glm::vec3(m[0])), glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))});
}

} // namespace

glm::vec4 SampleChannel(const assets::AnimationChannel& channel, const float time) {
	const auto& times = channel.times;
	if (times.empty()) return {0.0F, 0.0F, 0.0F, 1.0F};
	if (time <= times.front()) return KeyValue(channel, 0);
	if (time >= times.back()) return KeyValue(channel, times.size() - 1);

	// times[k] <= time < times[k + 1]
	const auto next = std::ranges::upper_bound(times, time);
	const auto k = static_cast<size_t>(next - times.begin()) - 1;
	const float gap = times[k + 1] - times[k];
	const float u = gap > 0.0F ? (time - times[k]) / gap : 0.0F;
	const bool rotation = channel.path == assets::ChannelPath::Rotation;

	switch (channel.interpolation) {
	case assets::Interpolation::Step: return KeyValue(channel, k);
	case assets::Interpolation::CubicSpline:
	{
		const glm::vec4 value = Spline(channel, k, u, gap);
		return rotation ? ToXyzw(glm::normalize(ToQuat(value))) : value;
	}
	case assets::Interpolation::Linear: break;
	}
	const glm::vec4 from = KeyValue(channel, k);
	const glm::vec4 to = KeyValue(channel, k + 1);
	if (!rotation) return glm::mix(from, to, u);
	// glm::slerp takes the short way round.
	return ToXyzw(glm::normalize(glm::slerp(ToQuat(from), ToQuat(to), u)));
}

std::vector<int>
BindChannels(const assets::MeshSkin& skin, const assets::AnimationClip& clip, std::vector<std::string>& unmatched) {
	std::vector<int> joints;
	joints.reserve(clip.channels.size());
	for (const assets::AnimationChannel& channel : clip.channels) {
		const auto found =
			channel.joint.empty() ? skin.joint_names.end() : std::ranges::find(skin.joint_names, channel.joint);
		if (found == skin.joint_names.end()) {
			joints.push_back(-1);
			if (!std::ranges::contains(unmatched, channel.joint)) unmatched.push_back(channel.joint);
			continue;
		}
		joints.push_back(static_cast<int>(found - skin.joint_names.begin()));
	}
	return joints;
}

std::vector<int> ParentFirstOrder(const assets::MeshSkin& skin) {
	const size_t count = skin.parents.size();
	enum class Mark : uint8_t { Unseen, Visiting, Done };
	std::vector<Mark> marks(count, Mark::Unseen);
	std::vector<int> order;
	order.reserve(count);
	std::vector<int> chain; // joints waiting on their ancestors, nearest last
	for (size_t start = 0; start < count; ++start) {
		// Walk up to the first ancestor already placed (or a root, or a cycle), then place the chain top-down.
		int joint = static_cast<int>(start);
		while (joint >= 0 && static_cast<size_t>(joint) < count && marks[joint] == Mark::Unseen) {
			marks[joint] = Mark::Visiting;
			chain.push_back(joint);
			joint = skin.parents[joint];
		}
		while (!chain.empty()) {
			const int placed = chain.back();
			chain.pop_back();
			marks[placed] = Mark::Done;
			order.push_back(placed);
		}
	}
	return order;
}

void PoseJoints(
	const assets::MeshSkin& skin,
	const assets::AnimationClip* clip,
	const std::span<const int> channel_joints,
	const std::span<const int> order,
	const float time,
	std::vector<glm::mat4>& joints
) {
	const size_t count = skin.rest_pose.size();
	std::vector<assets::JointTransform> local{skin.rest_pose};
	if (clip != nullptr) {
		const size_t channels = std::min(clip->channels.size(), channel_joints.size());
		for (size_t c = 0; c < channels; ++c) {
			const int joint = channel_joints[c];
			if (joint < 0 || static_cast<size_t>(joint) >= count) continue;
			Apply(clip->channels[c], SampleChannel(clip->channels[c], time), local[joint]);
		}
	}
	joints.resize(count);
	for (const int j : order) {
		if (j < 0 || static_cast<size_t>(j) >= count) continue;
		const int parent = static_cast<size_t>(j) < skin.parents.size() ? skin.parents[j] : -1;
		const bool has_parent = parent >= 0 && static_cast<size_t>(parent) < count && parent != j;
		joints[j] = has_parent ? joints[parent] * LocalMatrix(local[j]) : LocalMatrix(local[j]);
	}
}

PoseBounds PosedBounds(const assets::MeshSkin& skin, const std::span<const glm::mat4> joints) {
	const size_t count = std::min(skin.joint_radii.size(), joints.size());
	glm::vec3 low{0.0F};
	glm::vec3 high{0.0F};
	bool any = false;
	for (size_t j = 0; j < count; ++j) {
		if (skin.joint_radii[j] <= 0.0F) continue;
		const glm::vec3 center{joints[j][3]};
		const float radius = skin.joint_radii[j] * MaxAxisScale(joints[j]);
		low = any ? glm::min(low, center - radius) : center - radius;
		high = any ? glm::max(high, center + radius) : center + radius;
		any = true;
	}
	if (!any) return {};
	// Centered on the box around the spheres, wide enough to hold the farthest one.
	PoseBounds bounds{.center = (low + high) * 0.5F};
	for (size_t j = 0; j < count; ++j) {
		if (skin.joint_radii[j] <= 0.0F) continue;
		const float reach =
			glm::length(glm::vec3(joints[j][3]) - bounds.center) + (skin.joint_radii[j] * MaxAxisScale(joints[j]));
		bounds.radius = std::max(bounds.radius, reach);
	}
	return bounds;
}

bool UpdateSkeletonPose(
	SkeletonPose& pose,
	const PoseKey& key,
	const assets::MeshSkin& skin,
	const assets::AnimationClip* clip,
	std::vector<std::string>& unmatched
) {
	if (pose.version != 0 && pose.sampled == key) return false;
	const bool rebind = pose.version == 0
						|| pose.sampled.mesh != key.mesh
						|| pose.sampled.set != key.set
						|| pose.sampled.clip != key.clip;
	if (rebind) {
		pose.channel_joints = clip != nullptr ? BindChannels(skin, *clip, unmatched) : std::vector<int>{};
		pose.order = ParentFirstOrder(skin);
	}
	PoseJoints(skin, clip, pose.channel_joints, pose.order, key.time, pose.joints);
	pose.bounds = PosedBounds(skin, pose.joints);
	pose.sampled = key;
	pose.version = pose.version == UINT32_MAX ? 1U : pose.version + 1U; // 0 stays "never sampled"
	return true;
}

} // namespace engine::animation
