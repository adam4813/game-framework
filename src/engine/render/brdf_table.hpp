#pragma once

#include <cstdint>
#include <vector>

#include <glm/vec2.hpp>

// How much of a light that is the same from everywhere a surface reflects toward the camera, for the GGX, Smith and
// Schlick BRDF of lighting.wgsl. The other half of the split-sum approximation is the environment filter. CPU only.
namespace engine::render {

inline constexpr uint32_t kBrdfTableSize = 32;

// kBrdfTableSize rows, by roughness, of as many columns, by the cosine between the normal and the view. Both run from
// exactly 0 to exactly 1. A surface that reflects F0 head on reflects F0 * x + y, never more than 1.
[[nodiscard]] std::vector<glm::vec2> MakeBrdfTable();

} // namespace engine::render
