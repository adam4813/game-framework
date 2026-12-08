// The drawing side of runtime mesh Assets: until the Renderer exists, the render module uploads each mesh Asset's
// vertices once, rewrites its colors and UVs when the Asset's version moves, frees the GPU mesh when the Asset is gone,
// and draws every entity whose UseMesh pair targets it.

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::platform::DrawMaterial;
using engine::render::Material;
using engine::render::UseMesh;

namespace {

constexpr int kFirstHandle = 20;

// Hands out dynamic-mesh handles from kFirstHandle and records uploads, color and UV rewrites, unloads and draws.
class MeshPlatform : public engine::platform::HeadlessPlatform {
public:
	std::vector<int> uploaded;
	std::vector<size_t> uploadedVertexCounts;
	std::vector<int> recolored;
	std::vector<int> remapped;
	std::vector<glm::vec2> lastUVs;
	std::vector<int> unloaded;
	std::vector<int> drawn;
	std::vector<bool> drawnDepthWrites;

	int UploadDynamicMesh(
		const std::vector<glm::vec3>& vertices,
		const std::vector<uint32_t>&,
		const std::vector<glm::vec4>&,
		const std::vector<glm::vec2>&
	) override {
		const int handle = kFirstHandle + static_cast<int>(uploaded.size());
		uploaded.push_back(handle);
		uploadedVertexCounts.push_back(vertices.size());
		return handle;
	}
	void UnloadDynamicMesh(const int handle) override { unloaded.push_back(handle); }
	void DrawDynamicMesh(const int handle, const glm::mat4&, const DrawMaterial& material) override {
		drawn.push_back(handle);
		drawnDepthWrites.push_back(material.depth_write);
	}
	void UpdateDynamicMeshUVs(const int handle, const std::vector<glm::vec2>& uvs) override {
		remapped.push_back(handle);
		lastUVs = uvs;
	}
	void UpdateDynamicMeshColors(const int handle, const std::vector<glm::vec4>&) override {
		recolored.push_back(handle);
	}
};

// A world on the MeshPlatform with a camera at z = 10 looking down -Z. Frame() runs the render systems by hand in
// their registration order.
struct MeshDrawWorld {
	std::unique_ptr<engine::EngineContext> ctx;
	MeshPlatform* platform{nullptr};

	MeshDrawWorld() {
		auto recording = std::make_unique<MeshPlatform>();
		platform = recording.get();
		ctx = std::make_unique<engine::EngineContext>(std::move(recording));
		World()
			.entity("Camera")
			.set<engine::spatial::Transform>({.position = {0, 0, 10}})
			.set<engine::render::Camera>({});
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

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

	void Frame() const {
		for (const auto* name :
			 {"TransformPropagation",
			  "SyncDynamicMeshCache",
			  "Render3DBegin",
			  "RenderDynamicMeshes",
			  "Render3DTranslucent",
			  "Render3DEnd"}) {
			test_support::RunSystem(World(), name);
		}
	}
};

TEST(DynamicMeshDraw, AMeshIsUploadedOnceAndDrawnForEachUser) {
	const MeshDrawWorld w;
	const auto mesh = w.Mesh();
	w.User(mesh);
	w.User(mesh);

	w.Frame();
	w.Frame();

	EXPECT_EQ(w.platform->uploaded, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->uploadedVertexCounts, std::vector<size_t>{3});
	EXPECT_EQ(w.platform->drawn, (std::vector{kFirstHandle, kFirstHandle, kFirstHandle, kFirstHandle}));
}

TEST(DynamicMeshDraw, ANewerVersionRewritesTheColorsAndUVsInPlace) {
	const MeshDrawWorld w;
	const auto mesh = w.Mesh();
	w.Frame();

	const std::vector<glm::vec2> uvs{{0.5F, 0.5F}, {1, 0}, {1, 1}};
	engine::assets::UpdateMeshUVs(mesh, uvs);
	w.Frame();
	w.Frame();

	EXPECT_EQ(w.platform->uploaded, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->remapped, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->recolored, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->lastUVs, uvs);
}

TEST(DynamicMeshDraw, TheGpuMeshIsFreedWhenItsAssetGoes) {
	const MeshDrawWorld w;
	const auto mesh = w.Mesh();
	const auto user = w.User(mesh);
	w.Frame();

	mesh.destruct();
	w.Frame();

	EXPECT_EQ(w.platform->unloaded, std::vector{kFirstHandle});
	EXPECT_FALSE(user.has<UseMesh>(flecs::Wildcard));
	EXPECT_EQ(w.platform->drawn, std::vector{kFirstHandle});
}

TEST(DynamicMeshDraw, ATranslucentUserDrawsInTheTranslucentPassWithoutWritingDepth) {
	const MeshDrawWorld w;
	w.User(w.Mesh()).add<engine::render::Translucent>();

	w.Frame();

	EXPECT_EQ(w.platform->drawn, std::vector{kFirstHandle});
	EXPECT_EQ(w.platform->drawnDepthWrites, std::vector{false});
}

} // namespace
