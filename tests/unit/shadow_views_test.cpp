#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <span>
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

// The one map of a sun drawn without cascades.
ShadowView SunView(RenderFrame frame, const glm::vec3 direction = {0.0F, -1.0F, 0.0F}) {
	frame.settings.shadow_cascades = 1;
	const auto views = SunShadowViews(frame, Camera(), Sun(direction));
	EXPECT_EQ(views.size(), 1U);
	return views.empty() ? ShadowView{} : views.front();
}

std::vector<uint32_t> Casters(const RenderFrame& frame, const ShadowView& view) {
	std::vector<std::vector<uint32_t>> casters;
	CollectCasters(frame, std::span(&view, 1), casters);
	return casters.at(0);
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
	RenderFrame frame;
	frame.settings.shadow_cascades = 1;
	const auto views = SunShadowViews(frame, camera, Sun({-0.5F, -1.0F, -0.35F}));
	ASSERT_EQ(views.size(), 1U);
	for (const float depth : {0.01F, 80.0F}) {
		ExpectHeld(views.front(), kEye + glm::vec3{-16.0F, 9.0F, -depth});
		ExpectHeld(views.front(), kEye + glm::vec3{16.0F, -9.0F, -depth});
	}
}

TEST(SunShadowViews, CascadesSplitBetweenAnEvenAndALogarithmicDivision) {
	// 0.7 of the logarithmic split and 0.3 of the even one, from 0.01 m to 80 m.
	const std::vector<float> ends = CascadeSplits(4, 80.0F);
	ASSERT_EQ(ends.size(), 4U);
	EXPECT_NEAR(ends[0], 6.068F, 0.001F);
	EXPECT_NEAR(ends[1], 12.628F, 0.001F);
	EXPECT_NEAR(ends[2], 23.922F, 0.001F);
	EXPECT_NEAR(ends[3], 80.0F, 0.001F);
	EXPECT_NEAR(CascadeSplits(1, 25.0F).front(), 25.0F, 0.001F);
}

TEST(SunShadowViews, EachCascadeHoldsItsSliceOfTheView) {
	RenderFrame frame;
	const std::vector<float> ends = CascadeSplits(4, 80.0F);
	const auto views = SunShadowViews(frame, Camera(), Sun({-0.5F, -1.0F, -0.35F}));
	ASSERT_EQ(views.size(), 4U);
	float begin = kClipNear;
	for (size_t i = 0; i < views.size(); ++i) {
		for (const float depth : {begin, ends[i]}) {
			for (const glm::vec2 corner : {glm::vec2{-1.0F, -1.0F}, {1.0F, -1.0F}, {-1.0F, 1.0F}, {1.0F, 1.0F}}) {
				const glm::vec3 position = kEye + glm::vec3{corner * depth, -depth};
				ExpectHeld(views[i], position);
				// With 3 texels to spare, for the shadow filter's taps.
				const glm::vec2 clip = glm::abs(glm::vec2(Clip(views[i], position)));
				const auto size = static_cast<float>(frame.settings.shadow_map_size);
				EXPECT_LE(std::max(clip.x, clip.y), 1.0F - 6.0F / size);
			}
		}
		begin = ends[i];
	}
}

TEST(SunShadowViews, TheLightsShadowDistanceSetsTheReach) {
	RenderLight sun = Sun({0.0F, -1.0F, 0.0F});
	sun.shadow_distance = 20.0F;
	const auto views = SunShadowViews({}, Camera(), sun);
	ASSERT_EQ(views.size(), 4U);
	ExpectHeld(views.back(), kEye + glm::vec3{20.0F, 20.0F, -20.0F});
	EXPECT_GT(std::abs(Clip(views.back(), kEye + glm::vec3{0.0F, 0.0F, -80.0F}).y), 1.0F);

	sun.shadow_distance = 0.0F;
	EXPECT_TRUE(SunShadowViews({}, Camera(), sun).empty());
}

TEST(SunShadowViews, AViewTellsItsTexelsSizeAndItsDepth) {
	const ShadowView view = SunView({});
	const auto size = static_cast<float>(RenderFrame{}.settings.shadow_map_size);
	const glm::vec3 across = glm::inverse(glm::mat3(view.view_proj)) * glm::vec3{2.0F / size, 0.0F, 0.0F};
	EXPECT_NEAR(view.texel, glm::length(across), 0.0001F);
	const glm::vec3 along = glm::inverse(glm::mat3(view.view_proj)) * glm::vec3{0.0F, 0.0F, 1.0F};
	EXPECT_NEAR(view.depth * view.texel * size * 0.5F, glm::length(along), 0.01F);
}

// Where `position` lands in a map, in texels from its corner.
glm::dvec2 Texel(const ShadowView& view, const uint32_t size, const glm::vec3 position) {
	return (glm::dvec2(Clip(view, position)) * 0.5 + 0.5) * static_cast<double>(size);
}

TEST(SunShadowViews, AStillPointKeepsItsPlaceInItsTexelAsTheCameraMovesAndTurns) {
	constexpr double kTolerance = 0.02; // of a texel
	const glm::vec3 still{1.3F, 0.4F, -2.7F};
	const glm::vec3 other{-0.6F, 1.1F, -4.2F};
	for (const uint32_t size : {1024U, 2048U}) {
		RenderFrame frame;
		frame.settings.shadow_map_size = size;
		const auto views_from = [&](const glm::vec3 eye, const float yaw, const float pitch) {
			View camera = Camera();
			const glm::vec3 forward{std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch)};
			camera.view = glm::lookAt(eye, eye + forward, {0.0F, 1.0F, 0.0F});
			return SunShadowViews(frame, camera, Sun({-0.5F, -1.0F, -0.35F}));
		};
		const auto before = views_from(kEye, 0.0F, 0.0F);
		for (int step = 1; step <= 40; ++step) {
			const auto part = static_cast<float>(step);
			const auto after =
				views_from(kEye + glm::vec3{0.013F, 0.002F, -0.037F} * part, 0.011F * part, -0.007F * part);
			for (size_t i = 0; i < after.size(); ++i) {
				SCOPED_TRACE(testing::Message() << "step " << step << " cascade " << i << " size " << size);
				const glm::dvec2 moved = Texel(after[i], size, still) - Texel(before[i], size, still);
				EXPECT_NEAR(moved.x, std::round(moved.x), kTolerance);
				EXPECT_NEAR(moved.y, std::round(moved.y), kTolerance);
				// And the map keeps its scale: two points stay as many texels apart.
				const glm::dvec2 apart = Texel(after[i], size, other) - Texel(after[i], size, still);
				const glm::dvec2 were = Texel(before[i], size, other) - Texel(before[i], size, still);
				EXPECT_NEAR(glm::distance(apart, were), 0.0, kTolerance);
			}
		}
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

TEST(ShadowCasters, ALargeFramesViewsGetTheSameCastersAsOneAtATime) {
	RenderFrame frame;
	for (int i = 0; i < 10000; ++i) { // enough to cull each view on its own thread
		frame.draws.push_back(Caster({static_cast<float>(i % 100) - 50.0F, 1.0F, 50.0F - static_cast<float>(i / 100)}));
	}
	const auto views = SunShadowViews(frame, Camera(), Sun({-0.5F, -1.0F, -0.35F}));
	std::vector<std::vector<uint32_t>> casters;
	CollectCasters(frame, views, casters);

	ASSERT_EQ(casters.size(), 4U);
	for (size_t i = 0; i < views.size(); ++i) {
		EXPECT_FALSE(casters[i].empty());
		EXPECT_EQ(casters[i], Casters(frame, views[i])) << i;
	}
	EXPECT_LT(casters.front().size(), casters.back().size());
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
