// The CPU glTF loader behind mesh colliders and mesh Asset bounds. It builds a tiny .glb at test time (a translated
// quad) so no binary asset is committed, then checks the triangles come out assembled in the model's frame.

#include <filesystem>

#include <gtest/gtest.h>

#include "engine/platform/gltf_geometry.hpp"
#include "gltf_writer.hpp"

TEST(GltfGeometry, ALoadedModelYieldsEveryTriangleInTheNodesFrame) {
	const auto path = test_support::WriteQuadGlb("quad.glb");

	const auto geometry = engine::platform::LoadGltfGeometry(path.string());
	std::filesystem::remove(path);

	ASSERT_EQ(geometry.indices.size(), 6U);
	ASSERT_EQ(geometry.positions.size(), 4U);
	// The node's translation is applied: the quad spans x in [10, 11].
	EXPECT_FLOAT_EQ(geometry.positions[0].x, 10.0F);
	EXPECT_FLOAT_EQ(geometry.positions[2].x, 11.0F);
	EXPECT_FLOAT_EQ(geometry.positions[2].y, 1.0F);
	EXPECT_EQ(geometry.indices[3], 0U);
	EXPECT_EQ(geometry.indices[5], 3U);
}

TEST(GltfGeometry, AMissingFileYieldsNoGeometry) {
	EXPECT_TRUE(engine::platform::LoadGltfGeometry("does/not/exist.glb").Empty());
}
