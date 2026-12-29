#pragma once

#include <algorithm>
#include <cmath>

#include <glm/glm.hpp>

#include "render_components.hpp"

namespace engine::render {

// The widest a SpotLight's cone gets, in degrees from its axis: past it a flat shadow map of the cone would be nearly
// all edge. A PointLight lights more.
constexpr float kMaxSpotAngle = 80.0F;

// A spot light's cone, in degrees from its axis: 0 <= inner <= outer <= kMaxSpotAngle.
struct SpotCone {
	float inner{0.0F};
	float outer{0.0F};
};

// The cone `light` is drawn with. The outer angle is held to 0 (which lights nothing) to kMaxSpotAngle and the inner one
// to 0 to the outer, where the edge is hard. NaN counts as 0.
[[nodiscard]] inline SpotCone EffectiveCone(const SpotLight& light) {
	// fmax and fmin return the other argument for a NaN.
	const float outer = std::fmin(std::fmax(light.outer_angle, 0.0F), kMaxSpotAngle);
	return {.inner = std::fmin(std::fmax(light.inner_angle, 0.0F), outer), .outer = outer};
}

// How the shader dims a light by its cone: the square of saturate(cos(angle to the axis) * scale + offset), which is 1
// everywhere for a light without one.
struct ConeFade {
	float scale{0.0F};
	float offset{1.0F};
};
[[nodiscard]] inline ConeFade ConeFadeOf(const SpotCone& cone) {
	constexpr float kHardEdge = 1e-5F; // the least the cosine fades over, so equal angles divide by no zero
	const float outer = std::cos(glm::radians(cone.outer));
	const float scale = 1.0F / std::max(std::cos(glm::radians(cone.inner)) - outer, kHardEdge);
	return {.scale = scale, .offset = -outer * scale};
}

// `light` without its cone: the PointLight with its other fields.
[[nodiscard]] inline PointLight WithoutCone(const SpotLight& light) {
	return {
		.color = light.color,
		.intensity = light.intensity,
		.constant = light.constant,
		.linear = light.linear,
		.quadratic = light.quadratic,
		.range = light.range,
		.casts_shadows = light.casts_shadows,
	};
}

} // namespace engine::render
