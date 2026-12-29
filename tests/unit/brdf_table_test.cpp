// The BRDF table, against the BRDF added up over the light directions.

#include <algorithm>
#include <cmath>
#include <numbers>

#include <gtest/gtest.h>

#include "engine/render/brdf_table.hpp"

using engine::render::kBrdfTableSize;

namespace {

constexpr int kLast = kBrdfTableSize - 1;

// The share of a light from everywhere that a surface with an F0 of `f0` reflects to a view at `n_dot_v`, by the
// textbook BRDF: D * G * F / (4 * n_dot_l * n_dot_v), times n_dot_l, over the hemisphere.
double Integrated(const double n_dot_v, const double roughness, const double f0) {
	constexpr int kSteps = 1000;
	const double a2 = std::pow(roughness, 4.0);
	const auto smith = [a2](const double cosine) {
		return (std::sqrt(1.0 + a2 * (1.0 / (cosine * cosine) - 1.0)) - 1.0) / 2.0;
	};
	const double across_v = std::sqrt(1.0 - n_dot_v * n_dot_v);
	double total = 0.0;
	for (int i = 0; i < kSteps; ++i) {
		const double n_dot_l = (i + 0.5) / kSteps;
		const double across_l = std::sqrt(1.0 - n_dot_l * n_dot_l);
		for (int j = 0; j < kSteps; ++j) {
			const double angle = 2.0 * std::numbers::pi * (j + 0.5) / kSteps;
			const double v_dot_l = across_v * across_l * std::cos(angle) + n_dot_v * n_dot_l;
			const double half_length = std::sqrt(2.0 + 2.0 * v_dot_l);
			const double n_dot_h = (n_dot_l + n_dot_v) / half_length;
			const double v_dot_h = (1.0 + v_dot_l) / half_length;
			const double spread = n_dot_h * n_dot_h * (a2 - 1.0) + 1.0;
			const double d = a2 / (std::numbers::pi * spread * spread);
			const double g = 1.0 / (1.0 + smith(n_dot_l) + smith(n_dot_v));
			const double f = f0 + (1.0 - f0) * std::pow(1.0 - v_dot_h, 5.0);
			total += d * g * f / (4.0 * n_dot_v);
		}
	}
	return total * 2.0 * std::numbers::pi / (double{kSteps} * kSteps);
}

TEST(BrdfTable, HoldsWhatTheBrdfReflectsOfALightFromEverywhere) {
	const auto table = engine::render::MakeBrdfTable();
	for (const int row : {kLast / 2, kLast}) {
		for (const int column : {kLast / 4, kLast / 2, kLast}) {
			SCOPED_TRACE(testing::Message() << "row " << row << " column " << column);
			const auto entry = table[static_cast<size_t>(row) * kBrdfTableSize + column];
			const double n_dot_v = static_cast<double>(column) / kLast;
			const double roughness = static_cast<double>(row) / kLast;
			EXPECT_NEAR(entry.x + entry.y, Integrated(n_dot_v, roughness, 1.0), 0.01);
			EXPECT_NEAR(0.04 * entry.x + entry.y, Integrated(n_dot_v, roughness, 0.04), 0.005);
		}
	}
}

TEST(BrdfTable, AMirrorReflectsEverythingAndNoSurfaceMore) {
	const auto table = engine::render::MakeBrdfTable();
	for (int column = 0; column < static_cast<int>(kBrdfTableSize); ++column) {
		EXPECT_NEAR(table[column].x + table[column].y, 1.0F, 0.01F) << column;
	}
	for (const auto entry : table) {
		EXPECT_LE(entry.x + entry.y, 1.0001F);
	}
}

} // namespace
