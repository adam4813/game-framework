// The drawing side of runtime mesh Assets (ADR 0012): the Renderer uploads each mesh Asset once, rewrites it when the
// Asset's version moves, frees it when the Asset is gone, and draws every entity whose UseMesh pair targets it.

#include <memory>
#include <vector>

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "recording_renderer.hpp"

using engine::render::Material;
using engine::render::UseMesh;

namespace {

struct MeshDrawWorld : test_support::RenderedWorld {
	MeshDrawWorld() { AddCamera(); }

	[[nodiscard]] flecs::entity Mesh() const {
		return engine::assets::CreateMesh(
			World(),
			{
				.positions = {{0, 0, 0}, {1, 0, 0}, {1, 1, 0}},
				.indices = {0, 1, 2},
				.colors = {},
				.uvs = {},
			}
		);
	}

	flecs::entity User(const flecs::entity mesh) const {
		return World().entity().set<engine::spatial::Transform>({}).set<Material>({}).add<UseMesh>(mesh);
	}
};

std::vector<flecs::entity_t> MeshesOf(const std::vector<test_support::RecordingRenderer::Drawn>& pass) {
	std::vector<flecs::entity_t> ids;
	for (const auto& d : pass) {
		ids.push_back(d.item.mesh);
	}
	return ids;
}

TEST(DynamicMeshDraw, AMeshIsUploadedOnceAndDrawnForEachUser) {
	MeshDrawWorld w;
	const auto mesh = w.Mesh();
	w.User(mesh);
	w.User(mesh);

	w.Frame(2);

	EXPECT_EQ(w.renderer.meshes.uploaded, std::vector{mesh.id()});
	// A runtime mesh draws item by item, not through the instanced batch.
	EXPECT_EQ(MeshesOf(w.renderer.direct), (std::vector{mesh.id(), mesh.id()}));
	EXPECT_TRUE(w.renderer.batched.empty());
}

TEST(DynamicMeshDraw, ANewerVersionRewritesTheMeshInPlace) {
	MeshDrawWorld w;
	const auto mesh = w.Mesh();
	w.Frame();

	engine::assets::UpdateMeshUVs(mesh, {{0.5F, 0.5F}, {1, 0}, {1, 1}});
	w.Frame(2);

	EXPECT_EQ(w.renderer.meshes.uploaded, std::vector{mesh.id()});
	EXPECT_EQ(w.renderer.meshes.updated, std::vector{mesh.id()});
}

TEST(DynamicMeshDraw, TheGpuMeshIsFreedWhenItsAssetGoes) {
	MeshDrawWorld w;
	const auto mesh = w.Mesh();
	const auto user = w.User(mesh);
	w.Frame();
	const flecs::entity_t id = mesh.id();

	mesh.destruct();
	w.Frame();

	EXPECT_EQ(w.renderer.meshes.unloaded, std::vector{id});
	EXPECT_FALSE(user.has<UseMesh>(flecs::Wildcard));
	EXPECT_TRUE(w.renderer.direct.empty());
}

TEST(DynamicMeshDraw, ATranslucentUserDrawsInTheTranslucentPass) {
	MeshDrawWorld w;
	const auto mesh = w.Mesh();
	w.User(mesh).add<engine::render::Translucent>();

	w.Frame();

	EXPECT_EQ(MeshesOf(w.renderer.translucent), std::vector{mesh.id()});
	EXPECT_TRUE(w.renderer.direct.empty());
}

} // namespace
