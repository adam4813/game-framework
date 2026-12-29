#include "tone_curve.hpp"

#include <algorithm>
#include <cmath>

#include <glm/common.hpp>

namespace engine::render {

namespace {

constexpr float kKnee = 0.76F; // where compression starts
constexpr float kRoom = 1.0F - kKnee;

float Brightest(const glm::vec3 color) { return std::max({color.r, color.g, color.b}); }

} // namespace

glm::vec3 ToneMap(const glm::vec3 color, const float desaturation) {
	const float peak = Brightest(color);
	if (peak < kKnee) return color;
	const float shown = 1.0F - kRoom * kRoom / (peak + kRoom - kKnee);
	const float toward_white = 1.0F - 1.0F / (desaturation * (peak - shown) + 1.0F);
	return glm::mix(color * (shown / peak), glm::vec3(shown), toward_white);
}

glm::vec3 InverseToneMap(const glm::vec3 shown) {
	const glm::vec3 color = glm::clamp(shown, 0.0F, kToneMapWhite);
	const float peak = Brightest(color);
	if (peak < kKnee) return color;
	const float light = kRoom * kRoom / (1.0F - peak) + kKnee - kRoom;
	return color * (light / peak);
}

float ExposureScale(const float ev) { return std::exp2(ev); }

} // namespace engine::render
