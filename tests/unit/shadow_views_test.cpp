#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/render/render_passes.hpp"
#include "engine/render/shadow_views.hpp"

// The sun's shadow views and what they draw, over a hand-built RenderFrame with no world and no GPU.
namespace {

using namespace engine::render;

const glm::vec3 kEye{0.0F, 2.0F, 0.0F};

// A camera at kEye looking down -Z, 90 degrees high, square: at 80 m it sees 80 m to every side.
View Camera() {
	return {
		.view = glm::lookAt(kEye, kEye + glm::vec3{0.0F, 0.0F, -1.0F}, {0.0F, 1.0F, 0.0F}),
		.proj = glm::perspective(glm::radians(90.0F), 1.0F, kClipNear, kClipFar),
	};
}

RenderLight Sun(const glm::vec3 direction) {
	return {.kind = LightKind::Directional, .id = 1, .direction = direction, .casts_shadows = true};
}

DrawItem Caster(const glm::vec3 position, const float radius = 1.0F) {
	return {.bounds = {.center = position, .radius = radius}, .flags = draw_flags::kCastsShadow};
}

ShadowView SunView(const RenderFrame& frame, const glm::vec3 direction = {0.0F, -1.0F, 0.0F}) {
	const auto views = SunShadowViews(frame, Camera(), Sun(direction));
	EXPECT_EQ(views.size(), 1U);
	return views.empty() ? ShadowView{} : views.front();
}

std::vector<uint32_t> Casters(const RenderFrame& frame, const ShadowView& view) {
	std::vector<uint32_t> casters;
	CollectCasters(frame, view, casters);
	return casters;
}

glm::vec3 Clip(const ShadowView& view, const glm::vec3 position) { return view.view_proj * glm::vec4(position, 1.0F); }

void ExpectHeld(const ShadowView& view, const glm::vec3 position) {
	const glm::vec3 clip = Clip(view, position);
	EXPECT_LE(std::abs(clip.x), 1.0001F);
	EXPECT_LE(std::abs(clip.y), 1.0001F);
	EXPECT_GE(clip.z, -0.0001F);
	EXPECT_LE(clip.z, 1.0001F);
}

TEST(SunShadowViews, TheMapHoldsWhatTheCameraSeesOutTo80Meters) {
	for (const glm::vec3 direction : {glm::vec3{0.0F, -1.0F, 0.0F}, {-0.5F, -1.0F, -0.35F}, {1.0F, -0.1F, 0.0F}}) {
		const ShadowView view = SunView({}, direction);
		ExpectHeld(view, kEye);
		for (const glm::vec2 corner : {glm::vec2{-80.0F, -80.0F}, {80.0F, -80.0F}, {-80.0F, 80.0F}, {80.0F, 80.0F}}) {
			ExpectHeld(view, kEye + glm::vec3{corner, -80.0F});
		}
		// Reversed depth: nearer the light is greater.
		EXPECT_GT(Clip(view, kEye - direction).z, Clip(view, kEye).z);
	}
}

TEST(SunShadowViews, AnOrthographicCamerasViewIsHeldToo) {
	View camera = Camera();
	camera.projection = Projection::Orthographic;
	camera.proj = glm::ortho(-16.0F, 16.0F, -9.0F, 9.0F, kClipNear, kClipFar);
	const auto views = SunShadowViews({}, camera, Sun({-0.5F, -1.0F, -0.35F}));
	ASSERT_EQ(views.size(), 1U);
	for (const float depth : {0.01F, 80.0F}) {
		ExpectHeld(views.front(), kEye + glm::vec3{-16.0F, 9.0F, -depth});
		ExpectHeld(views.front(), kEye + glm::vec3{16.0F, -9.0F, -depth});
	}
}

TEST(SunShadowViews, ASunThatCastsNothingHasNone) {
	RenderLight sun = Sun({0.0F, -1.0F, 0.0F});
	sun.casts_shadows = false;
	EXPECT_TRUE(SunShadowViews({}, Camera(), sun).empty());
	EXPECT_TRUE(SunShadowViews({}, Camera(), MainDirectionalLight({})).empty()); // the default sun of a world with none
}

TEST(SunShadowViews, TheNearPlaneTakesInACasterBehindTheCameraAlongTheLight) {
	// The sun shines the way the camera looks and down; the caster is 300 m back toward it, far outside the slice.
	const glm::vec3 direction = glm::normalize(glm::vec3{0.0F, -0.5F, -1.0F});
	RenderFrame frame;
	frame.draws = {Caster(kEye - direction * 300.0F, 5.0F)};

	const ShadowView view = SunView(frame, direction);

	EXPECT_EQ(Casters(frame, view), std::vector<uint32_t>{0});
	ExpectHeld(view, kEye - direction * 305.0F);
	ExpectHeld(view, kEye + glm::vec3{0.0F, 0.0F, -80.0F});
}

TEST(SunShadowViews, OnlyACasterThatCanReachTheMapMovesTheNearPlane) {
	RenderFrame aside;
	aside.draws = {Caster({1000.0F, 500.0F, 0.0F})};
	RenderFrame not_casting;
	not_casting.draws = {Caster({0.0F, 500.0F, 0.0F})};
	not_casting.draws[0].flags = 0;

	EXPECT_EQ(SunView(aside).view_proj, SunView({}).view_proj);
	EXPECT_EQ(SunView(not_casting).view_proj, SunView({}).view_proj);
}

TEST(ShadowCasters, OnesOffScreenAreKeptAndOnesOutOfReachAreNot) {
	RenderFrame frame;
	frame.draws = {
		Caster({0.0F, 1.0F, -5.0F}),
		Caster({0.0F, 1.0F, 6.0F}),     // behind the camera
		Caster({0.0F, 100.0F, -20.0F}), // over it
		Caster({500.0F, 1.0F, -5.0F}),
	};
	EXPECT_EQ(Casters(frame, SunView(frame)), (std::vector<uint32_t>{0, 1, 2}));
}

TEST(ShadowCasters, CastShadowOffOnTheEntityOrItsModelPartDropsTheDraw) {
	RenderFrame frame;
	frame.materials = {{.fields = {.cast_shadow = false}}, {}};
	frame.draws = {Caster({0, 1, -5}), Caster({0, 1, -5}), Caster({0, 1, -5}), Caster({0, 1, -5})};
	frame.draws[0].flags = 0;
	frame.draws[1].part_material = 0;
	frame.draws[2].part_material = 1;
	frame.draws[3].flags |= draw_flags::kTranslucent; // casts as solid a shadow as an opaque one

	EXPECT_EQ(Casters(frame, SunView(frame)), (std::vector<uint32_t>{2, 3}));
}

} // namespace
