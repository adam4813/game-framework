// The SH9 of an Environment's gradient, against the light added up over the sphere direction by direction.

#include <algorithm>
#include <cmath>
#include <numbers>

#include <glm/geometric.hpp>
#include <gtest/gtest.h>

#include "engine/core/srgb.hpp"
#include "engine/render/environment_light.hpp"

using engine::core::Rgba;
using engine::render::DiffuseLight;
using engine::render::GradientDiffuse;
using engine::render::RenderEnvironment;

namespace {

constexpr Rgba kBlack{.r = 0, .g = 0, .b = 0, .a = 255};
constexpr Rgba kWhite{.r = 255, .g = 255, .b = 255, .a = 255};

const glm::vec3 kNormals[] = {
	{0.0F, 1.0F, 0.0F},
	{0.0F, -1.0F, 0.0F},
	{1.0F, 0.0F, 0.0F},
	{0.0F, 0.0F, -1.0F},
	glm::normalize(glm::vec3{1.0F, 2.0F, -0.5F}),
	glm::normalize(glm::vec3{-0.3F, -1.0F, 1.0F}),
};

// What a white surface facing `normal` scatters of a sky of 1 over a horizon and ground of 0: the light from every
// direction, by the cosine of its angle to the normal, over pi.
float LightOfWhiteSky(const glm::vec3 normal) {
	constexpr int kSteps = 400;
	constexpr double kPi = std::numbers::pi;
	double total = 0.0;
	for (int i = 0; i < kSteps; ++i) {
		const double up = -1.0 + (i + 0.5) * 2.0 / kSteps;
		const double across = std::sqrt(1.0 - up * up);
		for (int j = 0; j < kSteps; ++j) {
			const double angle = (j + 0.5) * 2.0 * kPi / kSteps;
			const double cosine =
				across * std::cos(angle) * normal.x + up * normal.y + across * std::sin(angle) * normal.z;
			total += std::max(up, 0.0) * std::max(cosine, 0.0);
		}
	}
	return static_cast<float>(total * (2.0 / kSteps) * (2.0 * kPi / kSteps) / kPi);
}

TEST(EnvironmentLight, AConstantGradientLightsEverySideWithExactlyItsColor) {
	constexpr Rgba kColor{.r = 120, .g = 130, .b = 150, .a = 255};
	const auto sh = GradientDiffuse({.sky = kColor, .horizon = kColor, .ground = kColor});
	for (const glm::vec3 normal : kNormals) {
		EXPECT_EQ(DiffuseLight(sh, normal), engine::core::ToLinear(kColor));
	}
}

TEST(EnvironmentLight, AGradientsLightIsTheSumOverAllDirections) {
	const auto sky = GradientDiffuse({.sky = kWhite, .horizon = kBlack, .ground = kBlack});
	const auto ground = GradientDiffuse({.sky = kBlack, .horizon = kBlack, .ground = kWhite});
	const auto horizon = GradientDiffuse({.sky = kBlack, .horizon = kWhite, .ground = kBlack});
	// What 3 bands leave out of the exact light.
	constexpr float kTolerance = 0.01F;
	for (const glm::vec3 normal : kNormals) {
		const float from_sky = LightOfWhiteSky(normal);
		const float from_ground = LightOfWhiteSky(-normal);
		EXPECT_NEAR(DiffuseLight(sky, normal).r, from_sky, kTolerance);
		EXPECT_NEAR(DiffuseLight(ground, normal).r, from_ground, kTolerance);
		EXPECT_NEAR(DiffuseLight(horizon, normal).r, 1.0F - from_sky - from_ground, 2.0F * kTolerance);
	}
}

TEST(EnvironmentLight, TheSideAwayFromAStrongLightIsBlackNotNegative) {
	const auto sh = GradientDiffuse({.sky = kWhite, .horizon = kBlack, .ground = kBlack});
	EXPECT_EQ(DiffuseLight(sh, {0.0F, -1.0F, 0.0F}), glm::vec3(0.0F));
}

} // namespace
