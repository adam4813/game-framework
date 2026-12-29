#pragma once

#include <glm/vec3.hpp>

// The curve that brings lit color, which can be brighter than white, to the screen: Khronos PBR Neutral without its
// Fresnel offset, and with its desaturation as a parameter. Colors are linear. The shaders' copy is
// assets/shaders/wgsl/color.wgsl: change both together. CPU only.
namespace engine::render {

// The brightest channel InverseToneMap brings back: white needs infinite light, and this still rounds to 255.
inline constexpr float kToneMapWhite = 0.997F;

// `color` as the screen shows it, in 0..1. A color whose brightest channel is up to 0.76 is unchanged; above that
// the brightest is compressed under 1 and the others keep their ratio to it. `desaturation` (0 or more; Khronos uses
// 0.15) then moves what was compressed toward white.
[[nodiscard]] glm::vec3 ToneMap(glm::vec3 color, float desaturation);

// The color ToneMap turns into `shown` at desaturation 0. Channels are clamped to 0..kToneMapWhite first.
[[nodiscard]] glm::vec3 InverseToneMap(glm::vec3 shown);

// What `ev` stops of exposure multiply the light by: 1 at 0, doubling with each stop.
[[nodiscard]] float ExposureScale(float ev);

} // namespace engine::render
