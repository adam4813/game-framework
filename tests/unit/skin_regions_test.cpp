// The posed-vertex pool's bookkeeping (render phase 2, #149 section 7): which region of the pool each skinned model
// owns, keyed by its entity, and which skins the compute pass must pose this Frame. Pure CPU: no GPU.

#include <cstdint>
#include <map>
#include <vector>

#include <gtest/gtest.h>

#include "engine/render/skin_regions.hpp"

using engine::render::SkinJob;
using engine::render::SkinPose;
using engine::render::SkinRegions;

namespace {

constexpr flecs::entity_t kRobot = 1001;
constexpr flecs::entity_t kCrate = 1002;
constexpr flecs::entity_t kRobotMesh = 501;
constexpr flecs::entity_t kCrateMesh = 502;
constexpr flecs::entity_t kBigMesh = 503;

// Posed vertices per mesh: the robot's 100, the crate's 40, a big one's 5000; any other mesh has none.
struct Meshes {
	std::map<flecs::entity_t, uint32_t> counts{{kRobotMesh, 100}, {kCrateMesh, 40}, {kBigMesh, 5000}};

	[[nodiscard]] uint32_t operator()(const flecs::entity_t mesh) const {
		const auto it = counts.find(mesh);
		return it != counts.end() ? it->second : 0;
	}
};

SkinPose Posed(const flecs::entity_t entity, const flecs::entity_t mesh, const uint32_t version) {
	return {.entity = entity, .mesh = mesh, .joint_count = 2, .pose_version = version};
}

std::vector<SkinJob> Sync(SkinRegions& regions, const std::vector<SkinPose>& skins) {
	std::vector<SkinJob> jobs;
	regions.Sync(skins, Meshes{}, jobs);
	return jobs;
}

TEST(SkinRegions, ANewPosedSkinGetsARegionOfItsMeshsVerticesAndIsPosed) {
	SkinRegions regions;

	const auto jobs = Sync(regions, {Posed(kRobot, kRobotMesh, 1)});

	ASSERT_EQ(jobs.size(), 1U);
	EXPECT_EQ(jobs[0].skin, 0U);
	EXPECT_EQ(jobs[0].region.vertex_count, 100U);
	const auto* region = regions.Find(kRobot);
	ASSERT_NE(region, nullptr);
	EXPECT_EQ(region->first_vertex, jobs[0].region.first_vertex);
	EXPECT_GE(regions.Capacity(), 100U);
}

TEST(SkinRegions, AnUnchangedPoseIsNotPosedAgainAndANewVersionIs) {
	SkinRegions regions;
	Sync(regions, {Posed(kRobot, kRobotMesh, 1)});

	EXPECT_TRUE(Sync(regions, {Posed(kRobot, kRobotMesh, 1)}).empty()); // paused: nothing to dispatch
	const auto jobs = Sync(regions, {Posed(kRobot, kRobotMesh, 2)});

	ASSERT_EQ(jobs.size(), 1U);
	EXPECT_EQ(jobs[0].region.first_vertex, regions.Find(kRobot)->first_vertex); // posed in place
}

TEST(SkinRegions, TwoSkinsOwnRegionsThatDoNotOverlap) {
	SkinRegions regions;

	const auto jobs = Sync(regions, {Posed(kRobot, kRobotMesh, 1), Posed(kCrate, kCrateMesh, 1)});

	ASSERT_EQ(jobs.size(), 2U);
	const auto robot = *regions.Find(kRobot);
	const auto crate = *regions.Find(kCrate);
	EXPECT_TRUE(
		robot.first_vertex + robot.vertex_count <= crate.first_vertex
		|| crate.first_vertex + crate.vertex_count <= robot.first_vertex
	);
	EXPECT_GE(regions.Capacity(), 140U);
}

TEST(SkinRegions, ASkinThatLeavesTheFrameFreesItsRegionForTheNext) {
	SkinRegions regions;
	Sync(regions, {Posed(kRobot, kRobotMesh, 1), Posed(kCrate, kCrateMesh, 1)});
	const uint32_t robot_first = regions.Find(kRobot)->first_vertex;
	const uint32_t capacity = regions.Capacity();

	Sync(regions, {Posed(kCrate, kCrateMesh, 1)});
	EXPECT_EQ(regions.Find(kRobot), nullptr);
	constexpr flecs::entity_t kSecondRobot = 1003;
	Sync(regions, {Posed(kCrate, kCrateMesh, 1), Posed(kSecondRobot, kRobotMesh, 1)});

	EXPECT_EQ(regions.Find(kSecondRobot)->first_vertex, robot_first);
	EXPECT_EQ(regions.Capacity(), capacity);
}

TEST(SkinRegions, AnEntityRecycledWithANewGenerationIsANewSkin) {
	SkinRegions regions;
	Sync(regions, {Posed(kRobot, kRobotMesh, 1)});
	const flecs::entity_t recycled = kRobot | (1ULL << 32U); // same id, next generation

	const auto jobs = Sync(regions, {Posed(recycled, kRobotMesh, 1)}); // the same version number, yet new

	EXPECT_EQ(jobs.size(), 1U);
	EXPECT_EQ(regions.Find(kRobot), nullptr);
	EXPECT_NE(regions.Find(recycled), nullptr);
}

TEST(SkinRegions, ASkinNotYetPosedOrWhoseMeshCannotBeSkinnedGetsNoRegion) {
	SkinRegions regions;
	SkinPose unposed = Posed(kRobot, kRobotMesh, 0);
	unposed.joint_count = 0;
	constexpr flecs::entity_t kNotUploaded = 599;

	const auto jobs = Sync(regions, {unposed, Posed(kCrate, kNotUploaded, 1)});

	EXPECT_TRUE(jobs.empty());
	EXPECT_EQ(regions.Find(kRobot), nullptr);
	EXPECT_EQ(regions.Find(kCrate), nullptr);
}

TEST(SkinRegions, AModelThatSwapsItsMeshIsPosedIntoARegionOfTheNewSize) {
	SkinRegions regions;
	Sync(regions, {Posed(kRobot, kRobotMesh, 1)});

	const auto jobs = Sync(regions, {Posed(kRobot, kCrateMesh, 1)});

	ASSERT_EQ(jobs.size(), 1U);
	EXPECT_EQ(regions.Find(kRobot)->vertex_count, 40U);
}

TEST(SkinRegions, AMeshUploadedAgainWithAnotherVertexCountGetsARegionOfItsNewSize) {
	SkinRegions regions;
	Sync(regions, {Posed(kRobot, kRobotMesh, 1)});
	Meshes reloaded;
	reloaded.counts[kRobotMesh] = 60;

	std::vector<SkinJob> jobs;
	regions.Sync(std::vector{Posed(kRobot, kRobotMesh, 1)}, reloaded, jobs);

	ASSERT_EQ(jobs.size(), 1U);
	EXPECT_EQ(regions.Find(kRobot)->vertex_count, 60U);
}

TEST(SkinRegions, GrowingThePoolPosesEverySkinAgain) {
	SkinRegions regions;
	Sync(regions, {Posed(kRobot, kRobotMesh, 1)});
	const uint32_t capacity = regions.Capacity();

	// The big mesh can't fit what's left, so the pool grows: its new buffer holds nothing posed yet.
	const auto jobs = Sync(regions, {Posed(kRobot, kRobotMesh, 1), Posed(kCrate, kBigMesh, 1)});

	EXPECT_GT(regions.Capacity(), capacity);
	EXPECT_GE(regions.Capacity(), 5100U);
	EXPECT_EQ(jobs.size(), 2U);
}

TEST(SkinRegions, AfterInvalidateEveryRegionIsPosedAgain) {
	SkinRegions regions;
	Sync(regions, {Posed(kRobot, kRobotMesh, 1), Posed(kCrate, kCrateMesh, 1)});

	regions.Invalidate(); // a lost device, or a Frame whose compute pass couldn't run
	const auto jobs = Sync(regions, {Posed(kRobot, kRobotMesh, 1), Posed(kCrate, kCrateMesh, 1)});

	EXPECT_EQ(jobs.size(), 2U);
}

} // namespace
