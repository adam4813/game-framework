#pragma once

#include <cmath>

#include <glm/vec3.hpp>

#include "core_types.hpp"

namespace engine::core {

// Authored colors (an Rgba, a vertex color, a color texture's texels) are sRGB-encoded. Lighting adds up linear light.
// These convert one channel of 0..1, as the sRGB standard (IEC 61966-2-1) does; alpha is never encoded.
[[nodiscard]] inline float SrgbToLinear(const float encoded) {
	return encoded <= 0.04045F ? encoded / 12.92F : std::pow((encoded + 0.055F) / 1.055F, 2.4F);
}

[[nodiscard]] inline float LinearToSrgb(const float linear) {
	return linear <= 0.0031308F ? linear * 12.92F : 1.055F * std::pow(linear, 1.0F / 2.4F) - 0.055F;
}

// `color`'s rgb as linear light, each channel in 0..1.
[[nodiscard]] inline glm::vec3 ToLinear(const Rgba color) {
	return {
		SrgbToLinear(static_cast<float>(color.r) / kRgbaChannelMax),
		SrgbToLinear(static_cast<float>(color.g) / kRgbaChannelMax),
		SrgbToLinear(static_cast<float>(color.b) / kRgbaChannelMax),
	};
}

} // namespace engine::core
