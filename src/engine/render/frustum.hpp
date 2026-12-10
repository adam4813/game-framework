#pragma once

#include <array>

#include <glm/glm.hpp>

namespace engine::render {

// Six world-space frustum planes extracted from a view-projection matrix, for sphere culling.
struct Frustum {
	// Each plane is (a, b, c, d) with a normalized normal; a point is inside when
	// dot(normal, p) + d >= 0.
	std::array<glm::vec4, 6> planes{};

	// Extracts the planes from a column-major view-projection matrix (Gribb-Hartmann method).
	void FromViewProj(const glm::mat4& view_proj);
	// True when a world-space bounding sphere is at least partially inside the frustum.
	[[nodiscard]] bool ContainsSphere(glm::vec3 center, float radius) const;
};

} // namespace engine::render
