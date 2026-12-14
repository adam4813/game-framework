#include "shape_mesh.hpp"

#include <numbers>

namespace engine::render {

namespace {

constexpr int kSphereRings = 16; // rows of quads from pole to pole
constexpr int kRoundSlices = 24; // columns of quads around a sphere or cylinder
constexpr float kTwoPi = 2.0F * std::numbers::pi_v<float>;

uint32_t VertexCount(const ShapeMesh& mesh) { return static_cast<uint32_t>(mesh.positions.size()); }

void AddVertex(ShapeMesh& mesh, const glm::vec3 position, const glm::vec3 normal, const glm::vec2 uv) {
	mesh.positions.push_back(position);
	mesh.normals.push_back(normal);
	mesh.uvs.push_back(uv);
}

// A square face of side 1 centered at `center`, facing `normal`, spanned by `right` and `up` (right x up = normal), so
// its two triangles wind counter-clockwise seen from the front. Its uv runs (0, 0) to (1, 1) along right and up, as
// raylib's generated cube's faces do.
void AddFace(
	ShapeMesh& mesh,
	const glm::vec3 center,
	const glm::vec3 normal,
	const glm::vec3 right,
	const glm::vec3 up
) {
	const uint32_t first = VertexCount(mesh);
	AddVertex(mesh, center - 0.5F * right - 0.5F * up, normal, {0.0F, 0.0F});
	AddVertex(mesh, center + 0.5F * right - 0.5F * up, normal, {1.0F, 0.0F});
	AddVertex(mesh, center + 0.5F * right + 0.5F * up, normal, {1.0F, 1.0F});
	AddVertex(mesh, center - 0.5F * right + 0.5F * up, normal, {0.0F, 1.0F});
	mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
}

ShapeMesh Cube() {
	ShapeMesh mesh;
	const glm::vec3 x{1.0F, 0.0F, 0.0F};
	const glm::vec3 y{0.0F, 1.0F, 0.0F};
	const glm::vec3 z{0.0F, 0.0F, 1.0F};
	AddFace(mesh, 0.5F * z, z, x, y);
	AddFace(mesh, -0.5F * z, -z, -x, y);
	AddFace(mesh, 0.5F * x, x, -z, y);
	AddFace(mesh, -0.5F * x, -x, z, y);
	AddFace(mesh, 0.5F * y, y, x, -z);
	AddFace(mesh, -0.5F * y, -y, x, z);
	return mesh;
}

ShapeMesh Plane() {
	ShapeMesh mesh;
	AddFace(mesh, glm::vec3(0.0F), {0.0F, 1.0F, 0.0F}, {1.0F, 0.0F, 0.0F}, {0.0F, 0.0F, -1.0F});
	return mesh;
}

// The point at `angle` around the Y axis on the unit circle in XZ, starting at +Z and turning toward +X.
glm::vec3 Around(const float angle) { return {std::sin(angle), 0.0F, std::cos(angle)}; }

ShapeMesh Sphere() {
	ShapeMesh mesh;
	constexpr int kColumns = kRoundSlices + 1; // the seam's column twice, with u 0 and 1
	for (int ring = 0; ring <= kSphereRings; ++ring) {
		const float polar = std::numbers::pi_v<float> * static_cast<float>(ring) / kSphereRings;
		for (int slice = 0; slice <= kRoundSlices; ++slice) {
			const float angle = kTwoPi * static_cast<float>(slice) / kRoundSlices;
			const glm::vec3 point = std::sin(polar) * Around(angle) + glm::vec3(0.0F, std::cos(polar), 0.0F);
			const glm::vec2 uv{static_cast<float>(slice) / kRoundSlices, static_cast<float>(ring) / kSphereRings};
			AddVertex(mesh, point, point, uv);
		}
	}
	for (int ring = 0; ring < kSphereRings; ++ring) {
		for (int slice = 0; slice < kRoundSlices; ++slice) {
			const auto at = [](const int r, const int s) { return static_cast<uint32_t>(r * kColumns + s); };
			const uint32_t top_left = at(ring, slice);
			const uint32_t top_right = at(ring, slice + 1);
			const uint32_t bottom_left = at(ring + 1, slice);
			const uint32_t bottom_right = at(ring + 1, slice + 1);
			// A pole's row of vertices sits on one point, so its quads are single triangles.
			if (ring != kSphereRings - 1) {
				mesh.indices.insert(mesh.indices.end(), {top_left, bottom_left, bottom_right});
			}
			if (ring != 0) {
				mesh.indices.insert(mesh.indices.end(), {top_left, bottom_right, top_right});
			}
		}
	}
	return mesh;
}

ShapeMesh Cylinder() {
	ShapeMesh mesh;
	const glm::vec3 up{0.0F, 1.0F, 0.0F};
	for (int slice = 0; slice <= kRoundSlices; ++slice) {
		const float angle = kTwoPi * static_cast<float>(slice) / kRoundSlices;
		const float u = static_cast<float>(slice) / kRoundSlices;
		AddVertex(mesh, Around(angle), Around(angle), {u, 0.0F});
		AddVertex(mesh, Around(angle) + up, Around(angle), {u, 1.0F});
	}
	for (uint32_t slice = 0; slice < kRoundSlices; ++slice) {
		const uint32_t bottom = slice * 2;
		const uint32_t top = bottom + 1;
		mesh.indices.insert(mesh.indices.end(), {bottom, bottom + 2, top + 2, bottom, top + 2, top});
	}
	// The caps: a fan around each end's center, wound to face out of the end.
	for (const float y : {0.0F, 1.0F}) {
		const glm::vec3 normal = y > 0.0F ? up : -up;
		const uint32_t center = VertexCount(mesh);
		AddVertex(mesh, {0.0F, y, 0.0F}, normal, {0.5F, 0.5F});
		for (int slice = 0; slice <= kRoundSlices; ++slice) {
			const glm::vec3 rim = Around(kTwoPi * static_cast<float>(slice) / kRoundSlices);
			AddVertex(mesh, rim + glm::vec3(0.0F, y, 0.0F), normal, {0.5F + 0.5F * rim.x, 0.5F + 0.5F * rim.z});
		}
		for (uint32_t slice = 0; slice < kRoundSlices; ++slice) {
			const uint32_t a = center + 1 + slice;
			if (y > 0.0F) {
				mesh.indices.insert(mesh.indices.end(), {center, a, a + 1});
			}
			else {
				mesh.indices.insert(mesh.indices.end(), {center, a + 1, a});
			}
		}
	}
	return mesh;
}

} // namespace

ShapeMesh MakeUnitShape(const UnitShape shape) {
	switch (shape) {
	case UnitShape::Cube: return Cube();
	case UnitShape::Sphere: return Sphere();
	case UnitShape::Plane: return Plane();
	case UnitShape::Cylinder: return Cylinder();
	}
	return {};
}

} // namespace engine::render
