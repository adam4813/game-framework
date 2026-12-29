// The SH9 of an Environment's gradient, against the light added up over the sphere direction by direction, and of an
// image, against the gradient's.

#include <algorithm>
#include <cmath>
#include <numbers>

#include <glm/geometric.hpp>
#include <gtest/gtest.h>

#include "engine/core/srgb.hpp"
#include "engine/render/environment_image.hpp"
#include "engine/render/environment_light.hpp"

using engine::core::Rgba;
using engine::render::DiffuseLight;
using engine::render::GradientDiffuse;
using engine::render::ImageDiffuse;
using engine::render::ImageDirection;
using engine::render::LightImage;
using engine::render::RenderEnvironment;
using engine::render::ShrinkLight;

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

TEST(EnvironmentImage, AnImageOfAGradientLightsAsTheGradientDoes) {
	const RenderEnvironment gradient{
		.sky = {.r = 90, .g = 160, .b = 255, .a = 255},
		.horizon = {.r = 60, .g = 60, .b = 60, .a = 255},
		.ground = {.r = 255, .g = 130, .b = 40, .a = 255},
	};
	LightImage image{.width = 300, .height = 200, .light = {}};
	for (int y = 0; y < image.height; ++y) {
		const float up = ImageDirection(image, 0.5F, static_cast<float>(y) + 0.5F, 0.0F).y;
		const glm::vec3 end = engine::core::ToLinear(up >= 0.0F ? gradient.sky : gradient.ground);
		const glm::vec3 light = glm::mix(engine::core::ToLinear(gradient.horizon), end, std::abs(up));
		image.light.insert(image.light.end(), static_cast<size_t>(image.width), light);
	}
	// The size the Renderer sums an image at, which 300 x 200 doesn't divide into evenly.
	const LightImage small = ShrinkLight(image.light, image.width, image.height, 64, 32);
	ASSERT_EQ(small.light.size(), 64U * 32U);

	const auto expected = GradientDiffuse(gradient);
	for (const float rotation : {0.0F, 1.0F}) {
		const auto sh = ImageDiffuse(small, rotation);
		for (size_t i = 0; i < sh.size(); ++i) {
			for (int c = 0; c < 3; ++c) {
				EXPECT_NEAR(sh[i][c], expected[i][c], 0.003F) << "coefficient " << i << ", channel " << c;
			}
		}
	}
}

TEST(EnvironmentImage, ItsMiddleLightsTheSideFacingMinusZUntilItIsTurned) {
	LightImage image{.width = 64, .height = 32, .light = std::vector<glm::vec3>(64 * 32, glm::vec3{0.0F})};
	image.light[16 * 64 + 32] = glm::vec3{1000.0F};
	const auto ahead = ImageDiffuse(image, 0.0F);
	EXPECT_GT(DiffuseLight(ahead, {0.0F, 0.0F, -1.0F}).r, 5.0F * DiffuseLight(ahead, {1.0F, 0.0F, 0.0F}).r);
	const auto turned = ImageDiffuse(image, std::numbers::pi_v<float> / 2.0F);
	EXPECT_NEAR(DiffuseLight(turned, {-1.0F, 0.0F, 0.0F}).r, DiffuseLight(ahead, {0.0F, 0.0F, -1.0F}).r, 1e-3F);
}

} // namespace
