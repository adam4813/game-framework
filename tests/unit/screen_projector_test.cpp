#include <gtest/gtest.h>

#include <cmath>

#include <glm/glm.hpp>

#include "engine/render/render_helpers.hpp"

using engine::render::Camera;
using engine::render::ScreenPoint;
using engine::render::ScreenProjector;

namespace {

constexpr float kWidth = 800.0F;
constexpr float kHeight = 600.0F;

// A perspective camera at the origin looking down -Z with +Y up: +X is screen right, +Y is screen up.
ScreenProjector MakeProjector() {
	Camera cam{};
	cam.aspect_ratio = kWidth / kHeight;
	engine::spatial::WorldTransform wt{};
	return ScreenProjector::Build(cam, wt, glm::vec3{0.0F, 0.0F, -1.0F}, kWidth, kHeight);
}

// Screen-space bearing from the viewport center, in degrees: 0 = right, 90 = down (screen y grows downward).
float BearingFromCenter(const glm::vec2 position) {
	const glm::vec2 d = position - glm::vec2{kWidth / 2.0F, kHeight / 2.0F};
	return glm::degrees(std::atan2(d.y, d.x));
}

} // namespace

// A point ahead of the camera lands on the pixels worked out by hand, from both ProjectPoint and Project.
// fov 60 (vertical) gives f = 1 / tan(30) = 1.7320508; aspect 4:3. For (1, -0.75, -6):
//   ndc.x = f / aspect * 1 / 6 = 0.2165064    -> x = (1 + 0.2165064) * 400 = 486.6025
//   ndc.y = f * -0.75 / 6     = -0.2165064   -> y = (1 + 0.2165064) * 300 = 364.9519
TEST(ScreenProjectorTest, point_in_front_projects_to_worked_pixels) {
	const ScreenProjector projector = MakeProjector();
	const glm::vec3 world{1.0F, -0.75F, -6.0F};

	const ScreenPoint point = projector.ProjectPoint(world);
	const glm::vec2 projected = projector.Project(world);

	EXPECT_FALSE(point.behind);
	EXPECT_NEAR(point.position.x, 486.6025F, 1e-3F);
	EXPECT_NEAR(point.position.y, 364.9519F, 1e-3F);
	EXPECT_NEAR(projected.x, 486.6025F, 1e-3F);
	EXPECT_NEAR(projected.y, 364.9519F, 1e-3F);
}

// A point ahead of the camera and inside the view frustum is on screen.
TEST(ScreenProjectorTest, point_in_front_inside_viewport_is_on_screen) {
	const ScreenPoint point = MakeProjector().ProjectPoint({0.5F, 0.5F, -10.0F});

	EXPECT_FALSE(point.behind);
	EXPECT_TRUE(point.on_screen);
}

// A point ahead of the camera but far off to the side lands outside the viewport, so it is not on screen.
TEST(ScreenProjectorTest, point_in_front_outside_viewport_is_off_screen) {
	const ScreenPoint point = MakeProjector().ProjectPoint({50.0F, 0.0F, -5.0F});

	EXPECT_FALSE(point.behind);
	EXPECT_FALSE(point.on_screen);
	EXPECT_GT(point.position.x, kWidth);
}

// Behind and to the left, the camera must turn left: the bearing points at the left edge (180 degrees).
TEST(ScreenProjectorTest, point_behind_left_points_left) {
	const ScreenPoint point = MakeProjector().ProjectPoint({-3.0F, 0.0F, 5.0F});

	EXPECT_TRUE(point.behind);
	EXPECT_FALSE(point.on_screen);
	EXPECT_NEAR(std::abs(BearingFromCenter(point.position)), 180.0F, 1e-3F);
}

// Behind and to the right, the camera must turn right: the bearing points at the right edge (0 degrees).
TEST(ScreenProjectorTest, point_behind_right_points_right) {
	const ScreenPoint point = MakeProjector().ProjectPoint({3.0F, 0.0F, 5.0F});

	EXPECT_TRUE(point.behind);
	EXPECT_FALSE(point.on_screen);
	EXPECT_NEAR(BearingFromCenter(point.position), 0.0F, 1e-3F);
}

// Behind, to the right and above, the camera must turn right and tilt up: right of center and above it.
TEST(ScreenProjectorTest, point_behind_right_and_up_points_right_and_up) {
	const ScreenPoint point = MakeProjector().ProjectPoint({4.0F, 2.0F, 3.0F});

	EXPECT_TRUE(point.behind);
	EXPECT_GT(point.position.x, kWidth / 2.0F);
	EXPECT_LT(point.position.y, kHeight / 2.0F);
}

// Directly behind, every bearing is as good as another: the position stays finite and off the center, at the bottom.
TEST(ScreenProjectorTest, point_directly_behind_is_finite_and_points_down) {
	const ScreenPoint point = MakeProjector().ProjectPoint({0.0F, 0.0F, 5.0F});

	EXPECT_TRUE(point.behind);
	ASSERT_TRUE(std::isfinite(point.position.x));
	ASSERT_TRUE(std::isfinite(point.position.y));
	EXPECT_NEAR(BearingFromCenter(point.position), 90.0F, 1e-3F);
}

// A point exactly in the camera plane (clip.w == 0) counts as behind and must not divide by zero.
TEST(ScreenProjectorTest, point_in_camera_plane_is_behind_and_finite) {
	const ScreenPoint point = MakeProjector().ProjectPoint({2.0F, 0.0F, 0.0F});

	EXPECT_TRUE(point.behind);
	ASSERT_TRUE(std::isfinite(point.position.x));
	ASSERT_TRUE(std::isfinite(point.position.y));
	EXPECT_GT(point.position.x, kWidth / 2.0F);
}

// Project keeps its sentinel for a point behind the camera.
TEST(ScreenProjectorTest, project_returns_sentinel_behind_camera) {
	const glm::vec2 screen = MakeProjector().Project({0.0F, 0.0F, 5.0F});

	EXPECT_FLOAT_EQ(screen.x, ScreenProjector::kBehindSentinel.x);
	EXPECT_FLOAT_EQ(screen.y, ScreenProjector::kBehindSentinel.y);
}
