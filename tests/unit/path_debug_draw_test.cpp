#include <algorithm>
#include <cstddef>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

namespace {

using engine::pathfinding::PathAgent;
using engine::render::Camera;
using engine::spatial::Transform;

// A world with the pathfinding module, a camera at the origin looking down -Z, and the path debug draw switched on.
struct DebugDrawWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();

	DebugDrawWorld() {
		ctx->GetModuleRegistry().Import(World(), {"pathfinding"});
		World().entity("Cam").set<Transform>({}).set<Camera>({});
		// The system starts disabled, and a query skips disabled entities, so find it by its path.
		World().lookup("engine::pathfinding::PathfindingModule::PathDebugDrawSystem").enable();
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void AddPath(std::vector<glm::vec3> waypoints) const {
		World().entity().set<PathAgent>(
			{.waypoints = std::make_shared<const std::vector<glm::vec3>>(std::move(waypoints))}
		);
	}

	void Step() const { engine::fixed_step::RunFrame(World(), 1.0F / 60.0F); }

	// How many commands of `kind` the Frame hands the Renderer on the Canvas.
	[[nodiscard]] std::ptrdiff_t Count(const engine::draw2d::DrawKind kind) const {
		return std::ranges::count(
			World().get<engine::render::RenderFrame>().canvas,
			kind,
			&engine::draw2d::DrawCommand::kind
		);
	}
};

} // namespace

// A path wholly in front of the camera draws each segment and each waypoint marker.
TEST(PathDebugDraw, path_in_front_draws_every_segment_and_marker) {
	const DebugDrawWorld w;
	w.AddPath({{-1.0F, 0.0F, -5.0F}, {0.0F, 0.0F, -6.0F}, {1.0F, 0.0F, -7.0F}});
	w.Step();

	EXPECT_EQ(w.Count(engine::draw2d::DrawKind::Line), 2);
	EXPECT_EQ(w.Count(engine::draw2d::DrawKind::Circle), 3);
}

// A waypoint behind the camera drops its marker and both segments that touch it.
TEST(PathDebugDraw, waypoint_behind_camera_skips_its_segments_and_marker) {
	const DebugDrawWorld w;
	w.AddPath({{-1.0F, 0.0F, -5.0F}, {0.0F, 0.0F, 4.0F}, {1.0F, 0.0F, -7.0F}, {2.0F, 0.0F, -8.0F}});
	w.Step();

	EXPECT_EQ(w.Count(engine::draw2d::DrawKind::Line), 1);   // only the last segment has both ends in front
	EXPECT_EQ(w.Count(engine::draw2d::DrawKind::Circle), 3); // every marker but the one behind
}
