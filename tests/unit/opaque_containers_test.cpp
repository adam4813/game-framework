#include <deque>
#include <list>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/core/core_module.hpp"
#include "engine/ecs/ecs.hpp"

namespace {

struct Point {
	float x{0.0F};
	float y{0.0F};
};

struct Bag {
	std::vector<int> ints;
	std::vector<Point> points;
	std::deque<std::string> names;
	std::list<int> chain;
	std::set<int> ids;
	std::map<std::string, int> counts;
};

flecs::world MakeWorld() {
	flecs::world world;
	world.import<engine::core::CoreModule>(); // std::string
	world.component<Point>().member<float>("x").member<float>("y");
	engine::ecs::RegisterVector<int>(world);
	engine::ecs::RegisterVector<Point>(world);
	engine::ecs::RegisterDeque<std::string>(world);
	engine::ecs::RegisterList<int>(world);
	engine::ecs::RegisterSet<int>(world);
	engine::ecs::RegisterMap<std::string, int>(world);
	world.component<Bag>()
		.member("ints", &Bag::ints)
		.member("points", &Bag::points)
		.member("names", &Bag::names)
		.member("chain", &Bag::chain)
		.member("ids", &Bag::ids)
		.member("counts", &Bag::counts);
	return world;
}

} // namespace

TEST(OpaqueContainers, SerializeEveryContainerInOrder) {
	flecs::world world = MakeWorld();
	Bag bag;
	bag.ints = {3, 1, 2};
	bag.points = {{1.0F, 2.0F}};
	bag.names = {"a", "b"};
	bag.chain = {7, 8};
	bag.ids = {9, 4};
	bag.counts = {{"x", 1}, {"a", 2}};
	const std::string json = world.to_json(&bag).c_str();
	EXPECT_NE(json.find("[3, 1, 2]"), std::string::npos) << json;
	EXPECT_NE(json.find("\"a\", \"b\""), std::string::npos) << json;
	EXPECT_NE(json.find("[7, 8]"), std::string::npos) << json;
	EXPECT_NE(json.find("[4, 9]"), std::string::npos) << json;
	EXPECT_NE(json.find("[{\"key\":\"a\", \"value\":2}, {\"key\":\"x\", \"value\":1}]"), std::string::npos) << json;
}

TEST(OpaqueContainers, JsonLoadsWritableContainers) {
	flecs::world world = MakeWorld();
	Bag bag;
	bag.ints = {9, 9, 9, 9};
	const char* json =
		R"({"ints": [3, 1, 2], "points": [{"x": 1, "y": 2}, {"x": 3, "y": 4}], "names": ["a", "b"], "chain": [7, 8, 9]})";
	ASSERT_NE(world.from_json(&bag, json), nullptr);
	EXPECT_EQ(bag.ints, (std::vector<int>{3, 1, 2}));
	ASSERT_EQ(bag.points.size(), 2U);
	EXPECT_FLOAT_EQ(bag.points[1].y, 4.0F);
	EXPECT_EQ(bag.names, (std::deque<std::string>{"a", "b"}));
	EXPECT_EQ(bag.chain, (std::list<int>{7, 8, 9}));
}

TEST(OpaqueContainers, ContainersAreNamedAfterTheirElements) {
	flecs::world world = MakeWorld();
	EXPECT_STREQ(world.component<std::vector<int>>().name().c_str(), "vector<i32>");
	EXPECT_STREQ(world.component<std::deque<std::string>>().name().c_str(), "deque<string>");
	EXPECT_STREQ((world.component<std::map<std::string, int>>().name().c_str()), "map<string, i32>");
	EXPECT_STREQ(world.component<std::vector<Point>>().name().c_str(), "vector<Point>");
}
