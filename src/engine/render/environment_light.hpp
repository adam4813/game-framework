#pragma once

#include <array>

#include <glm/vec3.hpp>

#include "render_frame.hpp"

// What a surface scatters of the environment's light. CPU only.
//
// The gradient: from a direction whose y is `up` (1 straight up, 0 level, -1 straight down) comes
//
//   mix(horizon, sky, up)      where up >= 0
//   mix(horizon, ground, -up)  where up < 0
//
// mixed as linear light, times the intensity. Everything that reads the gradient follows this definition.
namespace engine::render {

// Diffuse light by surface normal, as 9 spherical harmonics (bands 0 to 2). The cosine falloff and the harmonics' own
// constants are already in the coefficients, which multiply, in order:
//
//   1, x, y, z, xy, yz, zx, 3yy - 1, xx - zz
using DiffuseSh = std::array<glm::vec3, 9>;

// The diffuse light of `environment`'s gradient at intensity 1. Exact for a constant one, whose light is its color.
[[nodiscard]] DiffuseSh GradientDiffuse(const RenderEnvironment& environment);

// The light a white surface facing `normal` (unit length) scatters. Never negative, which the bare sum can be on the
// side facing away from a strong light. lighting.wgsl's environment_diffuse() is the same: change both together.
[[nodiscard]] glm::vec3 DiffuseLight(const DiffuseSh& sh, glm::vec3 normal);

} // namespace engine::render
