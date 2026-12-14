// The unit shapes a Renderer draws DrawShape items with, built on the CPU: each closes around its own volume with
// counter-clockwise front faces facing out, unit normals on the face's side, and the extents a DrawItem's shape_size
// scales (a 1 m cube about the origin, a unit sphere, a 1 m plane on XZ, a unit cylinder standing on y = 0).
#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/render/shape_mesh.hpp"

using engine::render::ShapeMesh;
using engine::render::UnitShape;

namespace {

constexpr float kEpsilon = 1e-4F;

// Checks every triangle of `mesh` is well formed and faces away from `inside` (front faces counter-clockwise, as
// WebGPU's and OpenGL's default), and that each corner's normal is unit length on the triangle's side.
void ExpectFacesOut(const ShapeMesh& mesh, const glm::vec3 inside) {
	ASSERT_FALSE(mesh.indices.empty());
	ASSERT_EQ(mesh.indices.size() % 3, 0U);
	ASSERT_EQ(mesh.normals.size(), mesh.positions.size());
	ASSERT_EQ(mesh.uvs.size(), mesh.positions.size());
	for (std::size_t t = 0; t < mesh.indices.size(); t += 3) {
		const uint32_t a = mesh.indices[t];
		const uint32_t b = mesh.indices[t + 1];
		const uint32_t c = mesh.indices[t + 2];
		ASSERT_LT(std::max({a, b, c}), mesh.positions.size());
		const glm::vec3 pa = mesh.positions[a];
		const glm::vec3 cross = glm::cross(mesh.positions[b] - pa, mesh.positions[c] - pa);
		ASSERT_GT(glm::length(cross), kEpsilon) << "triangle " << t / 3 << " has no area";
		const glm::vec3 centroid = (pa + mesh.positions[b] + mesh.positions[c]) / 3.0F;
		EXPECT_GT(glm::dot(cross, centroid - inside), 0.0F) << "triangle " << t / 3 << " faces in";
		for (const uint32_t corner : {a, b, c}) {
			EXPECT_NEAR(glm::length(mesh.normals[corner]), 1.0F, kEpsilon);
			EXPECT_GT(glm::dot(mesh.normals[corner], cross), 0.0F) << "triangle " << t / 3;
		}
	}
	for (const glm::vec2 uv : mesh.uvs) {
		EXPECT_GE(uv.x, 0.0F);
		EXPECT_LE(uv.x, 1.0F);
		EXPECT_GE(uv.y, 0.0F);
		EXPECT_LE(uv.y, 1.0F);
	}
}

} // namespace

TEST(ShapeMesh, TheCubeIsOneMetreAboutTheOrigin) {
	const ShapeMesh cube = MakeUnitShape(UnitShape::Cube);

	ExpectFacesOut(cube, glm::vec3(0.0F));
	EXPECT_EQ(cube.indices.size(), 36U); // 6 faces of 2 triangles
	for (const glm::vec3 p : cube.positions) {
		EXPECT_FLOAT_EQ(std::max({std::abs(p.x), std::abs(p.y), std::abs(p.z)}), 0.5F);
	}
}

TEST(ShapeMesh, TheSphereHasUnitRadius) {
	const ShapeMesh sphere = MakeUnitShape(UnitShape::Sphere);

	ExpectFacesOut(sphere, glm::vec3(0.0F));
	for (std::size_t i = 0; i < sphere.positions.size(); ++i) {
		EXPECT_NEAR(glm::length(sphere.positions[i]), 1.0F, kEpsilon);
		EXPECT_NEAR(glm::distance(sphere.normals[i], sphere.positions[i]), 0.0F, kEpsilon);
	}
}

TEST(ShapeMesh, ThePlaneLiesOnXzFacingUp) {
	const ShapeMesh plane = MakeUnitShape(UnitShape::Plane);

	ExpectFacesOut(plane, glm::vec3(0.0F, -1.0F, 0.0F));
	EXPECT_EQ(plane.indices.size(), 6U);
	for (const glm::vec3 p : plane.positions) {
		EXPECT_FLOAT_EQ(p.y, 0.0F);
		EXPECT_FLOAT_EQ(std::abs(p.x), 0.5F);
		EXPECT_FLOAT_EQ(std::abs(p.z), 0.5F);
	}
}

TEST(ShapeMesh, TheCylinderStandsOnTheGroundWithUnitRadiusAndHeight) {
	const ShapeMesh cylinder = MakeUnitShape(UnitShape::Cylinder);

	ExpectFacesOut(cylinder, glm::vec3(0.0F, 0.5F, 0.0F));
	float top = 0.0F;
	float bottom = 1.0F;
	float widest = 0.0F;
	for (const glm::vec3 p : cylinder.positions) {
		top = std::max(top, p.y);
		bottom = std::min(bottom, p.y);
		widest = std::max(widest, glm::length(glm::vec2(p.x, p.z)));
	}
	EXPECT_FLOAT_EQ(bottom, 0.0F);
	EXPECT_FLOAT_EQ(top, 1.0F);
	EXPECT_NEAR(widest, 1.0F, kEpsilon);
}
