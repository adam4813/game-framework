#include <cmath>
#include <cstdint>
#include <limits>
#include <random>
#include <set>
#include <vector>

#include <gtest/gtest.h>

#include "engine/spatial/uniform_grid_2d.hpp"

using engine::spatial::GridEntry;
using engine::spatial::UniformGrid2D;

namespace {

struct Circle {
	std::uint64_t id;
	glm::vec2 position;
	float radius;
};

std::vector<Circle> RandomCircles(std::mt19937& rng, const int count, const float spread, const float maxRadius) {
	std::uniform_real_distribution<float> pos(-spread, spread);
	std::uniform_real_distribution<float> rad(0.0F, maxRadius);
	std::vector<Circle> out;
	for (int i = 0; i < count; ++i) {
		out.push_back({.id = static_cast<std::uint64_t>(i + 1), .position = {pos(rng), pos(rng)}, .radius = rad(rng)});
	}
	return out;
}

void Fill(UniformGrid2D& grid, const std::vector<Circle>& circles) {
	grid.Clear();
	for (const Circle& c : circles) {
		grid.Add(c.id, c.position, c.radius);
	}
	grid.Rebuild();
}

// Every circle the brute-force scan says overlaps must be visited, each exactly once.
void ExpectReachesAllOverlaps(
	const UniformGrid2D& grid,
	const std::vector<Circle>& circles,
	const glm::vec2 point,
	const float range
) {
	std::vector<std::uint64_t> visited;
	grid.ForEachNear(point, range, [&](const GridEntry& e) { visited.push_back(e.entity); });
	const std::set<std::uint64_t> unique(visited.begin(), visited.end());
	EXPECT_EQ(unique.size(), visited.size()) << "an entry was visited twice";
	for (const Circle& c : circles) {
		if (glm::distance(c.position, point) <= range + c.radius) {
			EXPECT_TRUE(unique.contains(c.id)) << "missed entity " << c.id;
		}
	}
}

} // namespace

TEST(UniformGrid2D, NearQueryReachesEveryBruteForceOverlapWithMixedRadii) {
	std::mt19937 rng(1234);
	UniformGrid2D grid;
	grid.Resize(2.0F, 20.0F);
	const auto circles = RandomCircles(rng, 400, 18.0F, 5.0F);
	Fill(grid, circles);

	std::uniform_real_distribution<float> pos(-20.0F, 20.0F);
	std::uniform_real_distribution<float> ranges(0.0F, 6.0F);
	for (int q = 0; q < 200; ++q) {
		ExpectReachesAllOverlaps(grid, circles, {pos(rng), pos(rng)}, ranges(rng));
	}
}

TEST(UniformGrid2D, NearQuerySkipsDistantEntries) {
	std::mt19937 rng(5);
	UniformGrid2D grid;
	grid.Resize(2.0F, 40.0F);
	const auto circles = RandomCircles(rng, 500, 38.0F, 0.5F);
	Fill(grid, circles);

	int visited = 0;
	grid.ForEachNear({0.0F, 0.0F}, 2.0F, [&](const GridEntry&) { ++visited; });
	EXPECT_LT(visited, 100);
}

TEST(UniformGrid2D, LargeEntryIsFoundFromAFarCell) {
	UniformGrid2D grid;
	grid.Resize(1.0F, 10.0F);
	grid.Add(7, {-8.0F, 0.0F}, 6.0F); // reaches x = -2
	grid.Rebuild();

	std::vector<std::uint64_t> seen;
	grid.ForEachNear({-1.5F, 0.0F}, 0.1F, [&](const GridEntry& e) { seen.push_back(e.entity); });
	EXPECT_EQ(seen, (std::vector<std::uint64_t>{7}));
}

TEST(UniformGrid2D, PositionsOutsideTheExtentClampToEdgeCellsAndAreStillFound) {
	UniformGrid2D grid;
	grid.Resize(1.0F, 5.0F);
	const std::vector<Circle> circles = {
		{1, {100.0F, 0.0F}, 0.0F},
		{2, {-100.0F, -100.0F}, 0.5F},
		{3, {0.0F, 1e9F}, 0.0F},
		{4, {std::numeric_limits<float>::infinity(), 0.0F}, 0.0F},
		{5, {std::nanf(""), 0.0F}, 0.0F},
	};
	Fill(grid, circles);
	EXPECT_EQ(grid.Size(), circles.size());

	std::set<std::uint64_t> seen;
	grid.ForEachNear({100.0F, 0.0F}, 1.0F, [&](const GridEntry& e) { seen.insert(e.entity); });
	EXPECT_TRUE(seen.contains(1));
	seen.clear();
	grid.ForEachNear({-500.0F, -500.0F}, 1.0F, [&](const GridEntry& e) { seen.insert(e.entity); });
	EXPECT_TRUE(seen.contains(2));
	// Queries far outside, or with absurd or non-finite inputs, stay in bounds.
	grid.ForEachNear({1e12F, -1e12F}, 1e12F, [](const GridEntry&) {});
	grid.ForEachNear({std::nanf(""), 0.0F}, 1.0F, [](const GridEntry&) {});
}

TEST(UniformGrid2D, RefillWithTheSameCountReusesTheEntryBuffer) {
	std::mt19937 rng(99);
	UniformGrid2D grid;
	grid.Resize(2.0F, 20.0F);
	Fill(grid, RandomCircles(rng, 300, 25.0F, 2.0F)); // warm-up
	const GridEntry* before = grid.Data();
	ASSERT_NE(before, nullptr);

	Fill(grid, RandomCircles(rng, 300, 25.0F, 2.0F));
	EXPECT_EQ(grid.Data(), before);
	Fill(grid, RandomCircles(rng, 100, 25.0F, 2.0F)); // a smaller crowd still fits
	EXPECT_EQ(grid.Data(), before);
}

TEST(UniformGrid2D, ClearEmptiesQueriesAndRefillWorks) {
	UniformGrid2D grid;
	grid.Resize(1.0F, 4.0F);
	grid.Add(1, {0.0F, 0.0F}, 1.0F);
	grid.Rebuild();
	EXPECT_EQ(grid.Size(), 1U);

	grid.Clear();
	int count = 0;
	grid.ForEachNear({0.0F, 0.0F}, 10.0F, [&](const GridEntry&) { ++count; });
	EXPECT_EQ(count, 0);
	EXPECT_EQ(grid.MaxRadius(), 0.0F);

	grid.Add(2, {1.0F, 1.0F}, 0.0F);
	grid.Rebuild();
	grid.ForEachNear({1.0F, 1.0F}, 0.5F, [&](const GridEntry&) { ++count; });
	EXPECT_EQ(count, 1);
}

TEST(UniformGrid2D, UnsizedGridQueriesNothing) {
	const UniformGrid2D grid;
	int count = 0;
	grid.ForEachNear({0.0F, 0.0F}, 10.0F, [&](const GridEntry&) { ++count; });
	EXPECT_EQ(count, 0);
}
