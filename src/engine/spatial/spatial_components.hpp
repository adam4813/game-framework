#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace engine::spatial {

// The largest per-axis scale an affine matrix applies: the length of its longest basis column. A sphere of radius r
// placed by `m` fits in radius r * MaxAxisScale(m) (shear aside).
[[nodiscard]] inline float MaxAxisScale(const glm::mat4& m) {
	return glm::max(glm::length(glm::vec3(m[0])), glm::max(glm::length(glm::vec3(m[1])), glm::length(glm::vec3(m[2]))));
}

// Transform component: position, rotation (Euler radians), and scale, local to the parent.
struct Transform {
	glm::vec3 position{0.0F};
	glm::vec3 rotation{0.0F};
	glm::vec3 scale{1.0F};
};

// Orientation for Euler angles (radians) applied in the order `Transform` composes them: X, then Y, then Z about world
// axes, so the matrix is `Rz * Ry * Rx`.
[[nodiscard]] inline glm::quat EulerToQuat(const glm::vec3& euler) {
	const glm::quat qx = glm::angleAxis(euler.x, glm::vec3(1, 0, 0));
	const glm::quat qy = glm::angleAxis(euler.y, glm::vec3(0, 1, 0));
	const glm::quat qz = glm::angleAxis(euler.z, glm::vec3(0, 0, 1));
	return qz * qy * qx;
}

// WorldTransform component: world-space position, orientation (quaternion), and scale, plus the composed matrix.
//
// `Transform` stays Euler on disk and in scripts; the quaternion is derived runtime state. It carries an
// orientation that no Euler triple writes cleanly (a character on a wall under localized gravity) and spares the
// parented and physics paths an `eulerAngles` round trip. Computed and engine-owned, like the rest of this component.
struct WorldTransform {
	glm::vec3 position{0.0F};
	glm::quat orientation{1.0F, 0.0F, 0.0F, 0.0F};
	glm::vec3 scale{1.0F};
	glm::mat4 matrix{1.0F};

	void ComputeMatrix() {
		const glm::mat4 t = glm::translate(glm::mat4(1.0F), position);
		const glm::mat4 r = glm::mat4_cast(orientation);
		const glm::mat4 s = glm::scale(glm::mat4(1.0F), scale);
		matrix = t * r * s;
	}
};

// Tag: another module writes this entity's WorldTransform each Frame, so TransformPropagation leaves it alone. The module
// that moves the entity adds and removes it (physics does, with RigidBody). Setting Transform still seeds WorldTransform.
struct WorldTransformOwned {};

// Computes `world_transform` from a local Transform and the parent's WorldTransform (nullptr for a
// root entity). Shared by TransformPropagation and the OnSet seed so both agree on the result.
void ComposeWorldTransform(const Transform& local, const WorldTransform* parent_wt, WorldTransform& world_transform);

} // namespace engine::spatial
