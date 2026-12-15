// Skinned models posed on the CPU in a headless engine world (#292): PoseSkeletons samples once per Frame at most and
// only when the pose's key moves, and extraction hands the pose to the Renderer as a SkinPose over joint_matrices.

#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "gltf_writer.hpp"

using engine::animation::AnimationPlayer;
using engine::animation::SkeletonPose;
using engine::animation::UseAnimationSet;
using engine::render::DrawItem;
using engine::render::Material;
using engine::render::RenderFrame;
using engine::render::UseMesh;
using engine::spatial::Transform;

namespace {

constexpr float kTolerance = 1e-4F;

// A headless world with a camera, and a skinned quad file (two parts, Tip lifted from 2 to 4 up over 1 s by "Lift").
struct PoseWorld : test_support::EngineWorld {
	flecs::entity camera =
		World().entity("Camera").set<Transform>({.position = {0, 0, 10}}).set<engine::render::Camera>({});
	std::string path = test_support::WriteSkinnedQuadGlb("posed.glb", "", 2, {{.name = "Lift"}}).string();

	// An entity drawing the skinned quad at `position`, without an animation set.
	[[nodiscard]] flecs::entity Model(const glm::vec3 position = {0, 0, 0}) const {
		return World()
			.entity()
			.set<Transform>({.position = position})
			.set<Material>({})
			.add<UseMesh>(engine::assets::LoadMesh(World(), path));
	}

	// The same, playing "Lift" as `player` says.
	[[nodiscard]] flecs::entity Animated(const AnimationPlayer& player, const glm::vec3 position = {0, 0, 0}) const {
		return Model(position)
			.add<UseAnimationSet>(engine::assets::LoadAnimationSet(World(), path))
			.set<AnimationPlayer>(player);
	}

	[[nodiscard]] const RenderFrame& Frame() const { return World().get<RenderFrame>(); }

	[[nodiscard]] static uint32_t VersionOf(const flecs::entity e) {
		const auto* pose = e.try_get<SkeletonPose>();
		return pose != nullptr ? pose->version : 0U;
	}
};

TEST(SkeletonPose, ASkinnedModelWithNoPlayerIsPosedAtRestOnce) {
	PoseWorld w;
	const auto model = w.Model();

	w.Step(3);

	ASSERT_TRUE(model.has<SkeletonPose>());
	const auto& pose = model.get<SkeletonPose>();
	EXPECT_EQ(pose.version, 1U);
	ASSERT_EQ(pose.joints.size(), 2U);
	EXPECT_NEAR(pose.joints[1][3].y, 2.0F, kTolerance); // Tip where the file rests it
}

TEST(SkeletonPose, APlayingAnimationIsPosedEachFrameAtItsTime) {
	PoseWorld w;
	const auto model = w.Animated({.clip = "Lift"});

	w.Step();
	const uint32_t first = PoseWorld::VersionOf(model);
	w.Step();

	EXPECT_GT(first, 0U);
	EXPECT_EQ(PoseWorld::VersionOf(model), first + 1);
	// Two Frames into a 1 s lift from 2 to 4.
	const float time = model.get<AnimationPlayer>().time;
	EXPECT_NEAR(model.get<SkeletonPose>().joints[1][3].y, 2.0F + 2.0F * time, kTolerance);
}

// A gameplay scene, whose paused pipeline is the one that leaves AdvanceAnimation out.
struct PlaySceneTag {};

TEST(SkeletonPose, APausedAnimationIsNotSampledAgain) {
	PoseWorld w;
	engine::scene::RegisterScene<PlaySceneTag>(w.World(), std::make_shared<engine::scene::SceneBase>());
	engine::scene::ActivateScene<PlaySceneTag>(w.World());
	const auto model = w.Animated({.clip = "Lift"});
	w.Step(2);
	const uint32_t before = PoseWorld::VersionOf(model);

	w.World().add<engine::scene::Paused>();
	w.Step(3);

	EXPECT_GT(before, 0U);
	EXPECT_EQ(PoseWorld::VersionOf(model), before);
	ASSERT_EQ(w.Frame().skins.size(), 1U);
	EXPECT_EQ(w.Frame().skins[0].pose_version, before); // still handed over, unchanged
}

TEST(SkeletonPose, AStoppedPlayerIsNotSampledAgain) {
	PoseWorld w;
	const auto model = w.Animated({.clip = "Lift", .time = 0.5F, .playing = false});

	w.Step(3);

	EXPECT_EQ(PoseWorld::VersionOf(model), 1U);
}

TEST(SkeletonPose, ExtractionCopiesThePoseIntoOneSkinsEntryEveryPartShares) {
	PoseWorld w;
	const auto model = w.Animated({.clip = "Lift", .time = 0.5F, .playing = false}, {5, 0, 0});

	w.Step();

	const RenderFrame& frame = w.Frame();
	std::vector<DrawItem> draws;
	for (const DrawItem& d : frame.draws) {
		if (d.entity == model.id()) draws.push_back(d);
	}
	ASSERT_EQ(draws.size(), 2U);
	EXPECT_EQ(draws[0].extra, draws[1].extra);
	ASSERT_EQ(frame.skins.size(), 1U);
	const auto& skin = frame.skins.at(draws[0].extra);
	EXPECT_EQ(skin.mesh, draws[0].mesh);
	EXPECT_EQ(skin.joint_count, 2U);
	EXPECT_EQ(skin.pose_version, model.get<SkeletonPose>().version);
	EXPECT_FLOAT_EQ(skin.time, 0.5F); // what raylib still poses from
	EXPECT_NE(skin.animation_set, 0U);

	// Tip, halfway up its lift, is at (0, 3, 0) in model space: row y of its matrix ends in 3.
	ASSERT_EQ(frame.joint_matrices.size(), skin.joint_offset + 2U);
	const glm::vec4 tip_row_y = frame.joint_matrices[skin.joint_offset + 1][1];
	EXPECT_NEAR(tip_row_y.y, 1.0F, kTolerance);
	EXPECT_NEAR(tip_row_y.w, 3.0F, kTolerance);
}

TEST(SkeletonPose, EveryPartOfAPosedModelIsBoundedByThePosedSphere) {
	PoseWorld w;
	const auto model = w.Animated({.clip = "Lift", .time = 0.5F, .playing = false}, {5, 0, 0});

	w.Step();

	// Root's sphere (radius 1 round the origin) and Tip's (radius sqrt 2 round (0, 3, 0)) span y from -1 to 3 + sqrt 2,
	// so the sphere round both is centered halfway and reaches both ends; the model stands 5 along x.
	const float sqrt2 = std::sqrt(2.0F);
	int seen = 0;
	for (const DrawItem& d : w.Frame().draws) {
		if (d.entity != model.id()) continue;
		++seen;
		EXPECT_NEAR(d.bounds.center.x, 5.0F, kTolerance);
		EXPECT_NEAR(d.bounds.center.y, (2.0F + sqrt2) / 2.0F, kTolerance);
		EXPECT_NEAR(d.bounds.radius, (4.0F + sqrt2) / 2.0F, kTolerance);
	}
	EXPECT_EQ(seen, 2);
}

TEST(SkeletonPose, AnUnskinnedModelGetsNoPose) {
	PoseWorld w;
	const auto rigid = w.World().entity().set<Transform>({}).set<Material>({}).add<UseMesh>(
		engine::assets::LoadMesh(w.World(), test_support::WritePartsGlb("rigid.glb", 1).string())
	);

	w.Step();

	EXPECT_FALSE(rigid.has<SkeletonPose>());
	EXPECT_TRUE(w.Frame().skins.empty());
}

} // namespace
