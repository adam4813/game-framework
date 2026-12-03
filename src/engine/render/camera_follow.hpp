#pragma once

#include <cmath>

#include <glm/glm.hpp>

#include "engine/render/render_components.hpp"

namespace engine::render {

// Where a following camera ends up this frame, given where it is (`current`), where the target is, and the elapsed
// time. Pure and world-free so a unit test can assert the convergence numbers.
//
// The goal is `target + follow.offset`. With `smoothing <= 0` the camera lands on it exactly. Otherwise it closes the
// gap exponentially: the fraction left after `dt` seconds is exp(-dt / smoothing), so smoothing is the time constant
// in seconds and the camera reaches the same point after the same wall time at any frame rate (the per-frame lerp
// `current += (goal - current) * k` does not). The result is clamped to the bounds box when `use_bounds` is set.
[[nodiscard]] inline glm::vec3
FollowPosition(const CameraFollow& follow, const glm::vec3& current, const glm::vec3& target, const float dt) {
	const glm::vec3 goal = target + follow.offset;
	glm::vec3 next = goal;
	if (follow.smoothing > 0.0F) {
		const float blend = 1.0F - std::exp(-dt / follow.smoothing);
		next = current + (goal - current) * blend;
	}
	if (follow.use_bounds) {
		next = glm::clamp(next, follow.bounds_min, follow.bounds_max);
	}
	return next;
}

} // namespace engine::render
