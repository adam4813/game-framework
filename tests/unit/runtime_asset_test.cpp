// Runtime Assets (ADR 0012): an image or mesh a game makes at runtime is an Asset with no path, not shared, that lives
// until its maker destroys it. It changes by writing its data and bumping its version, never by calling the renderer.

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::assets::AssetPath;
using engine::assets::ImageData;
using engine::assets::MeshBounds;
using engine::assets::MeshData;
using engine::render::UseMesh;

namespace {

// A unit quad on the XY plane from (0, 0, 0) to (2, 1, 0), lifted 3 along Z.
MeshData Quad() {
	return {
		.positions = {{0, 0, 3}, {2, 0, 3}, {2, 1, 3}, {0, 1, 3}},
		.indices = {0, 1, 2, 0, 2, 3},
		.colors = std::vector<glm::vec4>(4, glm::vec4{1.0F}),
		.uvs = {{0, 0}, {1, 0}, {1, 1}, {0, 1}},
	};
}

TEST(RuntimeMesh, HasNoPathAndSurvivesUntilItsMakerDestroysIt) {
	const test_support::EngineWorld w;
	const flecs::entity mesh = engine::assets::CreateMesh(w.World(), Quad());
	const auto user = w.World().entity().add<UseMesh>(mesh);

	user.destruct();
	w.World().entity().add<UseMesh>(mesh).destruct();

	EXPECT_TRUE(mesh.is_alive());
	EXPECT_FALSE(mesh.has<AssetPath>());

	mesh.destruct();
	EXPECT_EQ(w.World().count<MeshData>(), 0);
}

TEST(RuntimeMesh, DestroyingItRemovesThePairsThatPointAtIt) {
	const test_support::EngineWorld w;
	const flecs::entity mesh = engine::assets::CreateMesh(w.World(), Quad());
	const auto user = w.World().entity().add<UseMesh>(mesh);

	mesh.destruct();

	EXPECT_FALSE(user.has<UseMesh>(flecs::Wildcard));
}

TEST(RuntimeMesh, KnowsItsBoundsHeadless) {
	const test_support::EngineWorld w;
	const flecs::entity mesh = engine::assets::CreateMesh(w.World(), Quad());

	const auto& bounds = mesh.get<MeshBounds>();
	EXPECT_EQ(bounds.min, glm::vec3(0, 0, 3));
	EXPECT_EQ(bounds.max, glm::vec3(2, 1, 3));
}

TEST(RuntimeMesh, AUvWriteBumpsTheVersion) {
	const test_support::EngineWorld w;
	const flecs::entity mesh = engine::assets::CreateMesh(w.World(), Quad());
	const std::vector<glm::vec2> uvs(4, glm::vec2{0.5F});

	engine::assets::UpdateMeshUVs(mesh, uvs);

	EXPECT_EQ(mesh.get<MeshData>().version, 1U);
	EXPECT_EQ(mesh.get<MeshData>().uvs, uvs);
}

TEST(RuntimeMesh, AColorWriteBumpsTheVersion) {
	const test_support::EngineWorld w;
	const flecs::entity mesh = engine::assets::CreateMesh(w.World(), Quad());
	const std::vector<glm::vec4> colors(4, glm::vec4{1.0F, 0.0F, 0.0F, 0.5F});

	engine::assets::UpdateMeshColors(mesh, colors);

	EXPECT_EQ(mesh.get<MeshData>().version, 1U);
	EXPECT_EQ(mesh.get<MeshData>().colors, colors);
}

TEST(RuntimeImage, UpdateImageWritesThePixelsAndBumpsTheVersion) {
	const test_support::EngineWorld w;
	const flecs::entity image = engine::assets::CreateImage(w.World(), 1, 1, {255, 255, 255, 255});

	engine::assets::UpdateImage(image, {10, 20, 30, 40});

	EXPECT_EQ(image.get<ImageData>().version, 1U);
	EXPECT_EQ(image.get<ImageData>().rgba, (std::vector<uint8_t>{10, 20, 30, 40}));
}

TEST(RuntimeImage, ItsSamplerIsDataSetByItsMaker) {
	const test_support::EngineWorld w;
	using engine::platform::TextureFilter;
	using engine::platform::TextureWrap;

	const flecs::entity plain = engine::assets::CreateImage(w.World(), 1, 1, {0, 0, 0, 255});
	const flecs::entity smooth = engine::assets::CreateImage(
		w.World(),
		1,
		1,
		{0, 0, 0, 255},
		{.filter = TextureFilter::Linear, .wrap = TextureWrap::Clamp}
	);

	EXPECT_EQ(plain.get<ImageData>().sampler.filter, TextureFilter::Nearest);
	EXPECT_EQ(plain.get<ImageData>().sampler.wrap, TextureWrap::Repeat);
	EXPECT_EQ(smooth.get<ImageData>().sampler.filter, TextureFilter::Linear);
	EXPECT_EQ(smooth.get<ImageData>().sampler.wrap, TextureWrap::Clamp);
}

} // namespace
