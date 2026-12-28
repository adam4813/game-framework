// The skeletal sampler on the CPU (#292): a clip's channels at one time, joints carried up their parents into model
// space, the sphere around the posed joints, and the pose version that moves only when the pose's key does.

#include <cmath>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/animation/skeleton_sampler.hpp"

using engine::animation::BindChannels;
using engine::animation::ParentFirstOrder;
using engine::animation::PosedBounds;
using engine::animation::PoseJoints;
using engine::animation::PoseKey;
using engine::animation::SampleChannel;
using engine::animation::SkeletonPose;
using engine::animation::UpdateSkeletonPose;
using engine::assets::AnimationChannel;
using engine::assets::AnimationClip;
using engine::assets::ChannelPath;
using engine::assets::Interpolation;
using engine::assets::MeshSkin;

namespace {

constexpr float kTolerance = 1e-5F;

// A translation along x through 0, 10 and 20 at 0, 1 and 2 seconds.
AnimationChannel Slide(const Interpolation interpolation) {
	return {
		.joint = "Root",
		.path = ChannelPath::Translation,
		.interpolation = interpolation,
		.times = {0.0F, 1.0F, 2.0F},
		.values = {{0, 0, 0, 0}, {10, 0, 0, 0}, {20, 0, 0, 0}},
	};
}

// Two joints: Root at the origin, and Tip, its child, 2 up; each joint's vertices within 1 of it.
MeshSkin TwoJoints() {
	return {
		.joint_names = {"Root", "Tip"},
		.parents = {-1, 0},
		.inverse_binds = {glm::mat4{1.0F}, glm::mat4{1.0F}},
		.rest_pose = {{}, {.translation = {0, 2, 0}}},
		.joint_radii = {1.0F, 1.0F},
	};
}

// A quarter turn about z, as a channel value (xyzw).
const glm::vec4 kQuarterTurnZ{0.0F, 0.0F, std::sqrt(0.5F), std::sqrt(0.5F)};

// A clip turning Root a quarter about z, held from 0 s.
AnimationClip TurnRoot() {
	return {
		.name = "Turn",
		.duration = 1.0F,
		.channels = {{
			.joint = "Root",
			.path = ChannelPath::Rotation,
			.interpolation = Interpolation::Step,
			.times = {0.0F},
			.values = {kQuarterTurnZ},
		}},
	};
}

std::vector<glm::mat4> Pose(const MeshSkin& skin, const AnimationClip* clip, const float time) {
	std::vector<std::string> unmatched;
	const std::vector<int> channels = clip != nullptr ? BindChannels(skin, *clip, unmatched) : std::vector<int>{};
	std::vector<glm::mat4> joints;
	PoseJoints(skin, clip, channels, ParentFirstOrder(skin), time, joints);
	return joints;
}

void ExpectNear(const glm::vec3 actual, const glm::vec3 expected) {
	EXPECT_NEAR(actual.x, expected.x, kTolerance);
	EXPECT_NEAR(actual.y, expected.y, kTolerance);
	EXPECT_NEAR(actual.z, expected.z, kTolerance);
}

TEST(SkeletonSampler, StepHoldsEachKeyframeUntilTheNext) {
	const AnimationChannel channel = Slide(Interpolation::Step);
	EXPECT_FLOAT_EQ(SampleChannel(channel, 0.5F).x, 0.0F);
	EXPECT_FLOAT_EQ(SampleChannel(channel, 1.0F).x, 10.0F);
	EXPECT_FLOAT_EQ(SampleChannel(channel, 1.99F).x, 10.0F);
}

TEST(SkeletonSampler, OutsideItsKeyframesAChannelHoldsTheFirstOrLastValue) {
	const AnimationChannel channel = Slide(Interpolation::Linear);
	EXPECT_FLOAT_EQ(SampleChannel(channel, -1.0F).x, 0.0F);
	EXPECT_FLOAT_EQ(SampleChannel(channel, 5.0F).x, 20.0F);
}

TEST(SkeletonSampler, LinearInterpolatesTranslationBetweenKeyframes) {
	EXPECT_FLOAT_EQ(SampleChannel(Slide(Interpolation::Linear), 1.25F).x, 12.5F);
}

TEST(SkeletonSampler, LinearTurnsRotationAlongTheShortArc) {
	const AnimationChannel turn{
		.joint = "Root",
		.path = ChannelPath::Rotation,
		.times = {0.0F, 1.0F},
		.values = {{0, 0, 0, 1}, kQuarterTurnZ},
	};
	// Halfway through a quarter turn is an eighth turn: (0, 0, sin 22.5°, cos 22.5°).
	const glm::vec4 half = SampleChannel(turn, 0.5F);
	EXPECT_NEAR(half.z, 0.3826834F, kTolerance);
	EXPECT_NEAR(half.w, 0.9238795F, kTolerance);
}

TEST(SkeletonSampler, CubicSplineFollowsGltfsHermiteSplineWithTangentsScaledByTheKeyframeGap) {
	// Keyframes 2 s apart: 0 leaving at slope 1, then 4 arriving flat. Halfway, glTF's spline gives
	// 0.5 * 0 + 0.125 * 2 * 1 + 0.5 * 4 - 0.125 * 2 * 0 = 2.25.
	const AnimationChannel channel{
		.joint = "Root",
		.path = ChannelPath::Translation,
		.interpolation = Interpolation::CubicSpline,
		.times = {0.0F, 2.0F},
		.values = {{0, 0, 0, 0}, {0, 0, 0, 0}, {1, 0, 0, 0}, {0, 0, 0, 0}, {4, 0, 0, 0}, {0, 0, 0, 0}},
	};
	EXPECT_FLOAT_EQ(SampleChannel(channel, 1.0F).x, 2.25F);
	EXPECT_FLOAT_EQ(SampleChannel(channel, 2.0F).x, 4.0F); // the keyframe's value, not a tangent
}

TEST(SkeletonSampler, AJointMovesWithItsParent) {
	const MeshSkin skin = TwoJoints();
	const AnimationClip turn = TurnRoot();

	const auto joints = Pose(skin, &turn, 0.0F);

	// Tip, 2 up from Root, is carried round with it: a quarter turn about z takes (0, 2, 0) to (-2, 0, 0).
	ASSERT_EQ(joints.size(), 2U);
	ExpectNear(glm::vec3(joints[1][3]), {-2, 0, 0});
}

TEST(SkeletonSampler, AParentListedAfterItsChildStillPosesFirst) {
	MeshSkin skin = TwoJoints();
	std::swap(skin.joint_names[0], skin.joint_names[1]);
	skin.parents = {1, -1};
	std::swap(skin.rest_pose[0], skin.rest_pose[1]);
	const AnimationClip turn = TurnRoot();

	const auto joints = Pose(skin, &turn, 0.0F);

	ExpectNear(glm::vec3(joints[0][3]), {-2, 0, 0}); // Tip is joint 0 here
}

TEST(SkeletonSampler, AJointNoChannelNamesKeepsItsRestAndAnUnmatchedNameIsReported) {
	MeshSkin skin = TwoJoints();
	skin.joint_names[1] = ""; // an unnamed joint matches nothing, not even an unnamed channel
	const AnimationClip clip{
		.name = "Elsewhere",
		.channels = {
			{.joint = "Hand", .times = {0.0F}, .values = {{5, 5, 5, 0}}},
			{.joint = "", .times = {0.0F}, .values = {{7, 7, 7, 0}}}
		},
	};

	std::vector<std::string> unmatched;
	const std::vector<int> channels = BindChannels(skin, clip, unmatched);
	std::vector<glm::mat4> joints;
	PoseJoints(skin, &clip, channels, ParentFirstOrder(skin), 0.0F, joints);

	EXPECT_EQ(channels, (std::vector<int>{-1, -1}));
	EXPECT_EQ(unmatched, (std::vector<std::string>{"Hand", ""}));
	ExpectNear(glm::vec3(joints[0][3]), {0, 0, 0});
	ExpectNear(glm::vec3(joints[1][3]), {0, 2, 0});
}

TEST(SkeletonSampler, NoClipGivesTheRestPose) {
	const auto joints = Pose(TwoJoints(), nullptr, 3.0F);

	ASSERT_EQ(joints.size(), 2U);
	ExpectNear(glm::vec3(joints[1][3]), {0, 2, 0});
}

TEST(SkeletonSampler, PosedBoundsSurroundEveryPosedJointsSphere) {
	const MeshSkin skin = TwoJoints();
	const AnimationClip turn = TurnRoot();

	// Rest: spheres of 1 round (0, 0, 0) and (0, 2, 0), from y = -1 to 3.
	const auto rest = PosedBounds(skin, Pose(skin, nullptr, 0.0F));
	ExpectNear(rest.center, {0, 1, 0});
	EXPECT_NEAR(rest.radius, 2.0F, kTolerance);

	// Turned: Tip's sphere is round (-2, 0, 0), so they span x = -3 to 1.
	const auto turned = PosedBounds(skin, Pose(skin, &turn, 0.0F));
	ExpectNear(turned.center, {-1, 0, 0});
	EXPECT_NEAR(turned.radius, 2.0F, kTolerance);
}

TEST(SkeletonSampler, AJointNoVertexFollowsIsLeftOutOfTheBounds) {
	MeshSkin skin = TwoJoints();
	skin.joint_radii = {1.0F, 0.0F};

	const auto bounds = PosedBounds(skin, Pose(skin, nullptr, 0.0F));

	ExpectNear(bounds.center, {0, 0, 0});
	EXPECT_NEAR(bounds.radius, 1.0F, kTolerance);
}

TEST(SkeletonSampler, ThePoseVersionMovesOnlyWithANewTimeClipOrSet) {
	const MeshSkin skin = TwoJoints();
	const AnimationClip turn = TurnRoot();
	SkeletonPose pose;
	std::vector<std::string> unmatched;
	const PoseKey at_zero{.mesh = 1, .set = 2, .clip = 0, .time = 0.0F};

	EXPECT_TRUE(UpdateSkeletonPose(pose, at_zero, skin, &turn, unmatched));
	EXPECT_EQ(pose.version, 1U);
	EXPECT_FALSE(UpdateSkeletonPose(pose, at_zero, skin, &turn, unmatched)); // same key: no work
	EXPECT_EQ(pose.version, 1U);

	PoseKey key = at_zero;
	key.time = 0.5F;
	EXPECT_TRUE(UpdateSkeletonPose(pose, key, skin, &turn, unmatched));
	EXPECT_EQ(pose.version, 2U);
	key.clip = 1;
	EXPECT_TRUE(UpdateSkeletonPose(pose, key, skin, &turn, unmatched));
	EXPECT_EQ(pose.version, 3U);
	key.set = 3;
	EXPECT_TRUE(UpdateSkeletonPose(pose, key, skin, &turn, unmatched));
	EXPECT_EQ(pose.version, 4U);
	EXPECT_FALSE(UpdateSkeletonPose(pose, key, skin, &turn, unmatched));
	EXPECT_EQ(pose.version, 4U);
	EXPECT_TRUE(unmatched.empty());
}

TEST(SkeletonSampler, TheRestPoseIsSampledOnce) {
	const MeshSkin skin = TwoJoints();
	SkeletonPose pose;
	std::vector<std::string> unmatched;
	const PoseKey rest{.mesh = 1};

	EXPECT_TRUE(UpdateSkeletonPose(pose, rest, skin, nullptr, unmatched));
	EXPECT_FALSE(UpdateSkeletonPose(pose, rest, skin, nullptr, unmatched));

	EXPECT_EQ(pose.version, 1U);
	ExpectNear(glm::vec3(pose.joints.at(1)[3]), {0, 2, 0});
	ExpectNear(pose.bounds.center, {0, 1, 0});
}

} // namespace
