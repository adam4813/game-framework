// A mesh collider is built from the model's mesh Asset (ADR 0012), the same import its bounds and drawing read.

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "gltf_writer.hpp"

using engine::physics::CollisionShape;
using engine::physics::MotionType;
using engine::physics::RigidBody;
using engine::physics::ShapeType;

namespace {

struct MeshColliderWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();
	// A unit quad in the XY plane on a node moved 10 along x: it spans (10, 0, 0) to (11, 1, 0).
	std::string path = test_support::WriteQuadGlb("collider.glb").string();

	MeshColliderWorld() { ctx->GetModuleRegistry().Import(World(), {"physics"}); }

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	flecs::entity Wall() const {
		return World()
			.entity("Wall")
			.set<RigidBody>({.motion_type = MotionType::Static})
			.set<CollisionShape>({.type = ShapeType::Mesh, .mesh_path = path});
	}
};

TEST(PhysicsMeshCollider, ARayHitsTheModelsTrianglesWhereTheFilePutsThem) {
	const MeshColliderWorld w;
	const flecs::entity wall = w.Wall();
	engine::fixed_step::RunFrame(w.World(), 1.0F / 60.0F);

	const auto hit = engine::physics::Raycast(
		w.World(),
		{.origin = {10.5F, 0.5F, 5.0F}, .direction = {0.0F, 0.0F, -1.0F}, .max_distance = 10.0F}
	);
	ASSERT_TRUE(hit.has_value());
	EXPECT_EQ(hit->entity, wall.id());
	EXPECT_NEAR(hit->distance, 5.0F, 1e-3F);

	// Beside the quad (x < 10) the ray passes.
	EXPECT_FALSE(
		engine::physics::Raycast(
			w.World(),
			{.origin = {9.5F, 0.5F, 5.0F}, .direction = {0.0F, 0.0F, -1.0F}, .max_distance = 10.0F}
		)
	);
}

// A system spawns through its stage, so the collider is built when the merge applies the components.
TEST(PhysicsMeshCollider, AWallASystemSpawnsCollidesToo) {
	const MeshColliderWorld w;
	bool spawned = false;
	w.World().system("SpawnWall").kind(flecs::OnUpdate).run([&](flecs::iter& it) {
		while (it.next()) {}
		if (spawned) return;
		spawned = true;
		it.stage()
			.entity()
			.set<RigidBody>({.motion_type = MotionType::Static})
			.set<CollisionShape>({.type = ShapeType::Mesh, .mesh_path = w.path});
	});
	engine::fixed_step::RunFrame(w.World(), 1.0F / 60.0F);
	engine::fixed_step::RunFrame(w.World(), 1.0F / 60.0F);

	EXPECT_TRUE(
		engine::physics::Raycast(
			w.World(),
			{.origin = {10.5F, 0.5F, 5.0F}, .direction = {0.0F, 0.0F, -1.0F}, .max_distance = 10.0F}
		)
	);
}

TEST(PhysicsMeshCollider, TheColliderReadsTheFilesOneMeshAsset) {
	const MeshColliderWorld w;
	w.Wall();

	EXPECT_EQ(w.World().count<engine::assets::MeshAsset>(), 1);
	EXPECT_TRUE(engine::assets::LoadMesh(w.World(), w.path).has<engine::assets::MeshAsset>());
	EXPECT_EQ(w.World().count<engine::assets::MeshAsset>(), 1);
}

} // namespace
