// The shadow debug views: the outlines of the sun's cascades in the Frame's lines.
#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine/render/shadow_debug.hpp"
#include "engine_world.hpp"

using engine::render::Line3D;
using engine::render::RenderFrame;
using engine::render::ShadowDebug;

namespace {

constexpr size_t kBoxEdges = 12;

TEST(ShadowDebug, TheFrustumOutlinesAreTheBoxesTheMapsHold) {
	test_support::EngineWorld w;
	w.World()
		.entity("Camera")
		.set<engine::spatial::Transform>({.position = {0.0F, 5.0F, 5.0F}})
		.set< engine::render::Camera>({});
	w.World().entity("Sun").set<engine::render::DirectionalLight>({.direction = {-0.5F, -1.0F, -0.35F}});
	w.World().set<engine::render::RenderSettings>({.shadow_cascades = 3});
	w.Step();
	EXPECT_TRUE(w.World().get<RenderFrame>().lines.empty()) << "off by default";

	w.World().set<ShadowDebug>({.color_cascades = true, .draw_frustums = true});
	w.Step();

	const auto& frame = w.World().get<RenderFrame>();
	EXPECT_TRUE(frame.settings.color_cascades);
	ASSERT_EQ(frame.lines.size(), 3 * kBoxEdges);
	const auto views = engine::render::SunShadowViews(frame, frame.views.front(), frame.lights.front());
	ASSERT_EQ(views.size(), 3U);
	for (size_t i = 0; i < frame.lines.size(); ++i) {
		const Line3D& line = frame.lines[i];
		EXPECT_EQ(line.color.r, engine::render::CascadeColor(static_cast<uint32_t>(i / kBoxEdges)).r);
		for (const glm::vec3 end : {line.from, line.to}) {
			const glm::vec4 clip = views[i / kBoxEdges].view_proj * glm::vec4(end, 1.0F);
			EXPECT_NEAR(std::abs(clip.x), 1.0F, 0.001F);
			EXPECT_NEAR(std::abs(clip.y), 1.0F, 0.001F);
			EXPECT_NEAR(std::abs(clip.z - 0.5F), 0.5F, 0.001F);
		}
	}
}

TEST(ShadowDebug, AShadowedSpotLightsFrustumIsOutlinedInItsColor) {
	test_support::EngineWorld w;
	w.World()
		.entity("Camera")
		.set<engine::spatial::Transform>({.position = {0.0F, 2.0F, 8.0F}})
		.set<engine::render::Camera>({});
	const auto spot = w.World()
						  .entity("Spot")
						  .set<engine::spatial::Transform>({.position = {0.0F, 2.0F, 0.0F}})
						  .set<engine::render::SpotLight>(
							  {.color = {.r = 10, .g = 200, .b = 30, .a = 255}, .range = 6.0F, .casts_shadows = true}
						  );
	w.World().set<ShadowDebug>({.draw_frustums = true});
	w.Step();
	const auto& frame = w.World().get<RenderFrame>();
	ASSERT_EQ(frame.lines.size(), kBoxEdges);
	for (const Line3D& line : frame.lines) {
		EXPECT_EQ(line.color.g, 200);
		// From the light's near plane to its range, the way it shines: -Z.
		EXPECT_LE(line.from.z, 0.0F);
		EXPECT_GE(line.from.z, -6.001F);
	}

	spot.get_mut<engine::render::SpotLight>().casts_shadows = false;
	w.Step();
	EXPECT_TRUE(w.World().get<RenderFrame>().lines.empty());
}

TEST(ShadowDebug, ASpotAndAPointLightOnOneEntityAreBothOutlined) {
	test_support::EngineWorld w;
	w.World()
		.entity("Camera")
		.set<engine::spatial::Transform>({.position = {0.0F, 2.0F, 8.0F}})
		.set<engine::render::Camera>({});
	w.World()
		.entity("Lamp")
		.set<engine::spatial::Transform>({.position = {0.0F, 2.0F, 0.0F}})
		.set<engine::render::PointLight>({.range = 6.0F, .casts_shadows = true})
		.set<engine::render::SpotLight>({.range = 6.0F, .casts_shadows = true});
	w.World().set<ShadowDebug>({.draw_frustums = true});
	w.Step();
	EXPECT_EQ(w.World().get<RenderFrame>().lines.size(), kBoxEdges + kBoxEdges + 8);
}

TEST(ShadowDebug, APointLightsSixFacesAreOneSmallCube) {
	test_support::EngineWorld w;
	w.World()
		.entity("Camera")
		.set<engine::spatial::Transform>({.position = {0.0F, 2.0F, 8.0F}})
		.set<engine::render::Camera>({});
	w.World()
		.entity("Lamp")
		.set<engine::spatial::Transform>({.position = {1.0F, 2.0F, 0.0F}})
		.set<engine::render::PointLight>({.range = 20.0F, .casts_shadows = true});
	w.World().set<ShadowDebug>({.draw_frustums = true});
	w.Step();
	const auto& frame = w.World().get<RenderFrame>();
	EXPECT_EQ(frame.lines.size(), kBoxEdges + 8); // and a line to each corner
	for (const Line3D& line : frame.lines) {
		EXPECT_LE(glm::distance(line.to, glm::vec3(1.0F, 2.0F, 0.0F)), 1.0F);
	}
}

} // namespace
