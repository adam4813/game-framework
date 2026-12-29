#include "brdf_table.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace engine::render {

namespace {

constexpr uint32_t kSamples = 512;
// At exactly 0 the terms divide by 0.
constexpr float kMinCosine = 1e-3F;
constexpr float kMinAlpha = 1e-4F;

// `i`'s bits mirrored about the binary point, in 0..1.
float RadicalInverse(uint32_t i) {
	float result = 0.0F;
	for (float digit = 0.5F; i != 0; i >>= 1U, digit *= 0.5F) {
		if ((i & 1U) != 0) result += digit;
	}
	return result;
}

glm::vec2 Reflected(const float n_dot_v, const float roughness) {
	const float alpha = std::max(roughness * roughness, kMinAlpha);
	const float a2 = alpha * alpha;
	const float across = std::sqrt(1.0F - n_dot_v * n_dot_v); // the view is (across, 0, n_dot_v)
	glm::vec2 total{0.0F};
	for (uint32_t i = 0; i < kSamples; ++i) {
		// A half vector drawn by the GGX distribution, and the light it reflects the view to.
		const float angle = 2.0F * std::numbers::pi_v<float> * (static_cast<float>(i) + 0.5F) / kSamples;
		const float u = RadicalInverse(i) + 0.5F / kSamples;
		const float n_dot_h = std::sqrt((1.0F - u) / (1.0F + (a2 - 1.0F) * u));
		const float h_across = std::sqrt(1.0F - n_dot_h * n_dot_h);
		const float v_dot_h = across * h_across * std::cos(angle) + n_dot_v * n_dot_h;
		const float n_dot_l = 2.0F * v_dot_h * n_dot_h - n_dot_v;
		if (n_dot_l <= 0.0F || v_dot_h <= 0.0F) continue;
		const float visibility = 0.5F
								 / (n_dot_l * std::sqrt(n_dot_v * n_dot_v * (1.0F - a2) + a2)
									+ n_dot_v * std::sqrt(n_dot_l * n_dot_l * (1.0F - a2) + a2));
		const float share = visibility * n_dot_l * 4.0F * v_dot_h / n_dot_h;
		const float grazing = std::pow(1.0F - v_dot_h, 5.0F);
		total += glm::vec2{(1.0F - grazing) * share, grazing * share};
	}
	// The samples overshoot by up to 2% at grazing views.
	return total / std::max(static_cast<float>(kSamples), total.x + total.y);
}

} // namespace

std::vector<glm::vec2> MakeBrdfTable() {
	constexpr float kLast = kBrdfTableSize - 1;
	std::vector<glm::vec2> table;
	table.reserve(size_t{kBrdfTableSize} * kBrdfTableSize);
	for (uint32_t row = 0; row < kBrdfTableSize; ++row) {
		for (uint32_t column = 0; column < kBrdfTableSize; ++column) {
			const float n_dot_v = std::max(static_cast<float>(column) / kLast, kMinCosine);
			table.push_back(Reflected(n_dot_v, static_cast<float>(row) / kLast));
		}
	}
	return table;
}

} // namespace engine::render
