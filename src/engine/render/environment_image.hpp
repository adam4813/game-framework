#pragma once

#include <span>
#include <vector>

#include <glm/vec3.hpp>

#include "environment_light.hpp"

// An Environment's image as light by direction. CPU only.
//
// The image is equirectangular: its middle looks down -z, where a camera that isn't turned looks, +x is to the right of
// that, and its top row is straight up. `rotation` turns it around +y, so at a quarter turn its middle looks down -x.
// environment.wgsl's image_light() reads it the same way: change both together.
namespace engine::render {

struct LightImage {
	int width{0};
	int height{0};
	std::vector<glm::vec3> light; // linear, row by row from the top
};

// `light`, `width` x `height`, averaged down to at most `max_width` x `max_height`. A side that already fits is kept.
[[nodiscard]] LightImage
ShrinkLight(std::span<const glm::vec3> light, int width, int height, int max_width, int max_height);

// The direction the texel at (column, row) looks in, 0.5 being the middle of the first.
[[nodiscard]] glm::vec3 ImageDirection(const LightImage& image, float column, float row, float rotation);

// The diffuse light of `image` at intensity 1, summed over every texel. A few thousand texels are plenty.
[[nodiscard]] DiffuseSh ImageDiffuse(const LightImage& image, float rotation);

} // namespace engine::render
