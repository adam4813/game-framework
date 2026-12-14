#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "render_frame.hpp"

// The unit shapes a Renderer draws DrawShape items with, built on the CPU (no GPU calls, so they are tested directly).
// A DrawItem scales its shape by shape_size before its transform; a capsule is a cylinder and two spheres.
namespace engine::render {

enum class UnitShape : uint8_t {
	Cube,     // 1 m on each side, centered on the origin
	Sphere,   // radius 1, centered on the origin
	Plane,    // 1 m by 1 m on the XZ plane, facing +Y
	Cylinder, // radius 1, height 1, standing on y = 0, capped
};
inline constexpr int kUnitShapeCount = 4;

// An indexed triangle list with one normal and uv per vertex. Front faces wind counter-clockwise and face out of the
// shape; normals are unit length. Each flat face has its own vertices, so its normal is the face's.
struct ShapeMesh {
	std::vector<glm::vec3> positions;
	std::vector<glm::vec3> normals;
	std::vector<glm::vec2> uvs;
	std::vector<uint32_t> indices;
};

[[nodiscard]] ShapeMesh MakeUnitShape(UnitShape shape);

// Calls `fn(UnitShape, model matrix)` for each unit shape `item` draws as: one, or three for a capsule (the cylinder
// body, shifted down half its height since it stands on y = 0, and a sphere at each end). The matrix takes the unit
// shape to the item's size and place. False, calling nothing, for a Mesh.
template<typename Fn>
bool ForEachUnitPart(const DrawItem& item, Fn&& fn) {
	const glm::mat4& t = item.transform;
	const glm::vec3 size = item.shape_size;
	const auto scaled = [](const glm::mat4& m, const glm::vec3 s) { return m * glm::scale(glm::mat4(1.0F), s); };
	switch (item.shape) {
	case DrawShape::Cube: fn(UnitShape::Cube, scaled(t, size)); return true;
	case DrawShape::Sphere: fn(UnitShape::Sphere, scaled(t, size)); return true;
	case DrawShape::Quad: fn(UnitShape::Plane, scaled(t, {size.x, 1.0F, size.z})); return true;
	case DrawShape::Capsule:
	{
		const float radius = size.x;
		const float height = size.y;
		const glm::mat4 up = glm::translate(t, {0.0F, height * 0.5F, 0.0F});
		const glm::mat4 down = glm::translate(t, {0.0F, -height * 0.5F, 0.0F});
		fn(UnitShape::Cylinder, scaled(down, {radius, height, radius}));
		fn(UnitShape::Sphere, scaled(up, glm::vec3(radius)));
		fn(UnitShape::Sphere, scaled(down, glm::vec3(radius)));
		return true;
	}
	case DrawShape::Mesh: return false;
	}
	return false;
}

} // namespace engine::render
