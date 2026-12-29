#include "environment_image.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace engine::render {

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

} // namespace

LightImage ShrinkLight(
	const std::span<const glm::vec3> light,
	const int width,
	const int height,
	const int max_width,
	const int max_height
) {
	LightImage out{.width = std::min(width, max_width), .height = std::min(height, max_height), .light = {}};
	out.light.reserve(static_cast<size_t>(out.width) * static_cast<size_t>(out.height));
	// The first of `from` texels that falls in texel `i` of `to`.
	const auto first = [](const int i, const int from, const int to) {
		return static_cast<int>(int64_t{i} * from / to);
	};
	for (int y = 0; y < out.height; ++y) {
		const int top = first(y, height, out.height);
		const int bottom = first(y + 1, height, out.height);
		for (int x = 0; x < out.width; ++x) {
			const int left = first(x, width, out.width);
			const int right = first(x + 1, width, out.width);
			glm::vec3 sum{0.0F};
			for (int row = top; row < bottom; ++row) {
				const auto texels = light.subspan(static_cast<size_t>(row) * static_cast<size_t>(width) + left);
				for (int i = 0; i < right - left; ++i) sum += texels[static_cast<size_t>(i)];
			}
			out.light.push_back(sum / static_cast<float>((bottom - top) * (right - left)));
		}
	}
	return out;
}

glm::vec3 ImageDirection(const LightImage& image, const float column, const float row, const float rotation) {
	const float down = row / static_cast<float>(image.height) * kPi; // from straight up
	const float turn = (column / static_cast<float>(image.width) - 0.5F) * 2.0F * kPi - rotation;
	return {std::sin(down) * std::sin(turn), std::cos(down), -std::sin(down) * std::cos(turn)};
}

DiffuseSh ImageDiffuse(const LightImage& image, const float rotation) {
	DiffuseSh sh{};
	const float columns = static_cast<float>(image.width);
	const float rows = static_cast<float>(image.height);
	for (int y = 0; y < image.height; ++y) {
		// A texel's share of the sphere, all of which add up to 1.
		const float row = static_cast<float>(y);
		const float share = (std::cos(row / rows * kPi) - std::cos((row + 1.0F) / rows * kPi)) / (2.0F * columns);
		for (int x = 0; x < image.width; ++x) {
			const glm::vec3 n = ImageDirection(image, static_cast<float>(x) + 0.5F, row + 0.5F, rotation);
			const glm::vec3 light = image.light[static_cast<size_t>(y) * static_cast<size_t>(image.width) + x] * share;
			// Each harmonic over the mean of its square, spread by the cosine lobe (1, 2/3 and 1/4 for bands 0, 1 and 2).
			sh[0] += light;
			sh[1] += light * (2.0F * n.x);
			sh[2] += light * (2.0F * n.y);
			sh[3] += light * (2.0F * n.z);
			sh[4] += light * (15.0F / 4.0F * n.x * n.y);
			sh[5] += light * (15.0F / 4.0F * n.y * n.z);
			sh[6] += light * (15.0F / 4.0F * n.z * n.x);
			sh[7] += light * (5.0F / 16.0F * (3.0F * n.y * n.y - 1.0F));
			sh[8] += light * (15.0F / 16.0F * (n.x * n.x - n.z * n.z));
		}
	}
	return sh;
}

} // namespace engine::render
