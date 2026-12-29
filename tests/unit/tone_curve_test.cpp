// The tone curve that brings lit color to the screen, and the inverse unlit colors, 3D lines and the clear color are
// drawn with so they come out as authored.

#include <algorithm>
#include <cmath>

#include <gtest/gtest.h>

#include "engine/core/srgb.hpp"
#include "engine/render/tone_curve.hpp"

using engine::core::LinearToSrgb;
using engine::core::Rgba;
using engine::core::ToLinear;
using engine::render::ExposureScale;
using engine::render::InverseToneMap;
using engine::render::kToneMapWhite;
using engine::render::ToneMap;

namespace {

int ToByte(const float linear) { return static_cast<int>(std::lround(LinearToSrgb(linear) * 255.0F)); }

TEST(Srgb, ConvertsByTheStandard) {
	EXPECT_NEAR(engine::core::SrgbToLinear(188.0F / 255.0F), 0.5029F, 1e-4F);
	EXPECT_NEAR(engine::core::SrgbToLinear(5.0F / 255.0F), 0.001518F, 1e-6F);
	EXPECT_NEAR(LinearToSrgb(0.5F), 0.7354F, 1e-4F);
}

TEST(ToneCurve, EveryEightBitColorComesBackFromItsInverse) {
	for (int peak = 0; peak < 256; ++peak) {
		for (int other = 0; other <= peak; ++other) {
			const Rgba authored{
				static_cast<uint8_t>(peak),
				static_cast<uint8_t>(other),
				static_cast<uint8_t>(peak / 2)
			};
			const glm::vec3 shown = ToneMap(InverseToneMap(ToLinear(authored)), 0.0F);
			ASSERT_EQ(ToByte(shown.r), authored.r) << peak << ", " << other;
			ASSERT_EQ(ToByte(shown.g), authored.g) << peak << ", " << other;
			ASSERT_EQ(ToByte(shown.b), authored.b) << peak << ", " << other;
		}
	}
}

TEST(ToneCurve, TheInverseRisesAndStopsJustUnderWhite) {
	float previous = -1.0F;
	for (int i = 0; i <= 996; ++i) {
		const float light = InverseToneMap(glm::vec3(static_cast<float>(i) / 1000.0F)).r;
		EXPECT_GT(light, previous) << i;
		previous = light;
	}
	EXPECT_LT(kToneMapWhite, 1.0F);
	EXPECT_EQ(InverseToneMap(glm::vec3(1.0F)), InverseToneMap(glm::vec3(kToneMapWhite)));
	EXPECT_TRUE(std::isfinite(InverseToneMap(glm::vec3(1.0F)).r));
}

// Worked by hand from Khronos' reference, without its Fresnel offset: a peak of 2 is shown at 1 - 0.0576 / 1.48.
TEST(ToneCurve, LeavesDarkColorsAloneAndCompressesBrightOnesKeepingTheirHue) {
	EXPECT_EQ(ToneMap({0.7F, 0.2F, 0.0F}, 0.15F), glm::vec3(0.7F, 0.2F, 0.0F));

	const glm::vec3 bright = ToneMap({2.0F, 1.0F, 0.0F}, 0.0F);
	EXPECT_NEAR(bright.r, 0.96108F, 1e-4F);
	EXPECT_NEAR(bright.g, 0.48054F, 1e-4F);
	EXPECT_EQ(bright.b, 0.0F);
}

TEST(ToneCurve, DesaturationMovesBrightColorsTowardWhite) {
	const glm::vec3 bright = ToneMap({2.0F, 0.0F, 0.0F}, 0.15F);
	EXPECT_NEAR(bright.r, 0.96108F, 1e-4F);
	EXPECT_NEAR(bright.g, 0.12957F, 1e-4F);
	EXPECT_EQ(bright.g, bright.b);
}

TEST(ToneCurve, ExposureDoublesTheLightWithEachStop) {
	EXPECT_EQ(ExposureScale(0.0F), 1.0F);
	EXPECT_EQ(ExposureScale(1.0F), 2.0F);
	EXPECT_EQ(ExposureScale(-2.0F), 0.25F);
}

} // namespace
