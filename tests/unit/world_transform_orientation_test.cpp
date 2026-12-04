#include <numbers>

#include <gtest/gtest.h>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "engine/engine.hpp"

using engine::spatial::ComposeWorldTransform;
using engine::spatial::EulerToQuat;
using engine::spatial::Transform;
using engine::spatial::WorldTransform;

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kEps = 1e-5F;

// True when the two orientations are the same rotation (q and -q are).
bool SameRotation(const glm::quat& a, const glm::quat& b) { return std::abs(glm::dot(a, b)) > 1.0F - kEps; }

void ExpectMatrixNear(const glm::mat4& a, const glm::mat4& b) {
	for (int c = 0; c < 4; ++c) {
		for (int r = 0; r < 4; ++r) EXPECT_NEAR(a[c][r], b[c][r], kEps) << "column " << c << " row " << r;
	}
}

TEST(WorldTransformOrientation, AnUnrotatedRootHasTheIdentityOrientation) {
	WorldTransform wt;
	ComposeWorldTransform(Transform{.position = {1.0F, 2.0F, 3.0F}}, nullptr, wt);
	EXPECT_EQ(wt.orientation, (glm::quat{1.0F, 0.0F, 0.0F, 0.0F}));
	EXPECT_EQ(wt.position, (glm::vec3{1.0F, 2.0F, 3.0F}));
}

TEST(WorldTransformOrientation, ARootOrientationIsTheQuaternionOfItsEulerAngles) {
	const glm::vec3 euler{0.3F, -1.1F, 0.7F};
	WorldTransform wt;
	ComposeWorldTransform(Transform{.rotation = euler}, nullptr, wt);
	EXPECT_TRUE(SameRotation(wt.orientation, EulerToQuat(euler)));
	// The composed matrix still rotates Rz * Ry * Rx, whatever the quaternion path does.
	const glm::mat4 expected = glm::rotate(glm::mat4(1.0F), euler.z, glm::vec3(0, 0, 1))
							   * glm::rotate(glm::mat4(1.0F), euler.y, glm::vec3(0, 1, 0))
							   * glm::rotate(glm::mat4(1.0F), euler.x, glm::vec3(1, 0, 0));
	ExpectMatrixNear(wt.matrix, expected);
}

TEST(WorldTransformOrientation, ComputeMatrixFromTheOrientationMatchesTheComposedMatrix) {
	WorldTransform wt;
	ComposeWorldTransform(
		Transform{.position = {4.0F, 5.0F, 6.0F}, .rotation = {0.4F, 0.9F, -0.2F}, .scale = {2.0F, 1.0F, 3.0F}},
		nullptr,
		wt
	);
	const glm::mat4 composed = wt.matrix;
	wt.ComputeMatrix();
	ExpectMatrixNear(wt.matrix, composed);
}

TEST(WorldTransformOrientation, AParentedChildComposesItsParentsOrientation) {
	WorldTransform parent;
	ComposeWorldTransform(Transform{.rotation = {0.0F, kPi / 2.0F, 0.0F}}, nullptr, parent);
	WorldTransform child;
	ComposeWorldTransform(
		Transform{.position = {0.0F, 0.0F, 1.0F}, .rotation = {0.0F, 0.0F, kPi / 2.0F}},
		&parent,
		child
	);
	EXPECT_TRUE(SameRotation(child.orientation, parent.orientation * EulerToQuat({0.0F, 0.0F, kPi / 2.0F})));
	// A quarter turn about Y sends local +Z to world +X.
	EXPECT_NEAR(child.position.x, 1.0F, kEps);
	EXPECT_NEAR(child.position.z, 0.0F, kEps);
}

TEST(WorldTransformOrientation, AnUnrotatedChildOfARotatedParentInheritsItsOrientation) {
	WorldTransform parent;
	ComposeWorldTransform(Transform{.rotation = {0.5F, 0.0F, 0.0F}}, nullptr, parent);
	WorldTransform child;
	ComposeWorldTransform(Transform{.position = {1.0F, 0.0F, 0.0F}}, &parent, child);
	EXPECT_TRUE(SameRotation(child.orientation, parent.orientation));
}

TEST(WorldTransformOrientation, AWallOrientationPastGimbalLockRoundTripsThroughTheMatrix) {
	// Pitch of exactly 90 degrees is where Euler angles lose a degree of freedom; the quaternion does not.
	WorldTransform wt;
	wt.orientation = glm::angleAxis(kPi / 2.0F, glm::normalize(glm::vec3{1.0F, 1.0F, 0.0F}));
	wt.ComputeMatrix();
	const glm::vec3 up = glm::vec3(wt.matrix * glm::vec4(0.0F, 1.0F, 0.0F, 0.0F));
	EXPECT_NEAR(glm::length(up), 1.0F, kEps);
	EXPECT_NEAR(up.x, 0.5F, kEps);
	EXPECT_NEAR(up.y, 0.5F, kEps);
}

} // namespace
