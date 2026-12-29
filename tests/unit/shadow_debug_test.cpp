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

} // namespace
