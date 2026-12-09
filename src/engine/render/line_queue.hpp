#pragma once

#include <vector>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"

namespace engine::render {

// One world-space line segment for the 3D pass.
struct Line3D {
	glm::vec3 from{0.0F};
	glm::vec3 to{0.0F};
	core::Rgba color{.r = 255, .g = 255, .b = 255, .a = 255};
};

// Singleton: the lines to draw this Frame. Any system before OnStore (or a scene's Tick) pushes onto `lines`;
// extraction moves them into RenderFrame::lines, which empties the queue, and the Renderer draws them in the 3D pass,
// depth-tested against the scene. So a line shows for the one Frame it was pushed in: push it again every Frame to keep
// it on screen. The move happens in every scene, so the queue never grows, with or without a Renderer.
struct LineQueue {
	std::vector<Line3D> lines;
};

} // namespace engine::render
