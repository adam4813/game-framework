#include <memory>
#include <sstream>
#include <string>

#include <gtest/gtest.h>

#include <flecs.h>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include "engine/core/json_util.hpp"
#include "engine/level/level_module.hpp"
#include "temp_directory.hpp"

using nlohmann::json;

namespace {

TEST(JsonFieldParsers, AWellFormedArrayParses) {
	const auto j = json::parse(R"({"v": [1, 2, 3], "c": [10, 20, 30, 40]})");

	EXPECT_EQ(engine::core::JVec3(j, "v", glm::vec3{0.0F}), glm::vec3(1.0F, 2.0F, 3.0F));
	EXPECT_EQ(engine::core::JRgba(j, "c", {}).b, 30);
}

TEST(JsonFieldParsers, AnArrayTooShortFallsBackToTheDefault) {
	const auto j = json::parse(R"({"v": [1, 2]})");

	EXPECT_EQ(engine::core::JVec3(j, "v", glm::vec3{7.0F}), glm::vec3{7.0F});
}

TEST(JsonFieldParsers, NonNumericElementsFallBackToTheDefaultInsteadOfThrowing) {
	const auto j = json::parse(R"({"v": ["a", "b", "c"], "p": [1, "x"], "c": [1, 2, "3", 4]})");

	EXPECT_EQ(engine::core::JVec3(j, "v", glm::vec3{7.0F}), glm::vec3{7.0F});
	EXPECT_EQ(engine::core::JVec2(j, "p", glm::vec2{5.0F}), glm::vec2{5.0F});
	EXPECT_EQ(engine::core::JRgba(j, "c", {.r = 9}).r, 9);
}

struct Probe {
	int value{0};
};

struct Marker {};

TEST(LevelLoading, AComponentWithAWronglyTypedValueIsSkippedAndTheRestOfTheEntityLoads) {
	flecs::world world;
	world.import<engine::level::LevelModule>();
	world.component<Probe>();
	world.component<Marker>();
	engine::level::RegisterComponentLoader(world, "probe", [](const flecs::entity e, const json& j) {
		e.set<Probe>({.value = j.at("value").get<int>()}); // throws on a string value
	});
	engine::level::RegisterTag<Marker>(world, "marker");

	const int count = engine::level::LoadLevelFromSource(
		world,
		R"({"entities": [{"name": "Thing", "components": {"probe": {"value": "seven"}, "marker": {}}}]})"
	);

	EXPECT_EQ(count, 1);
	const auto thing = world.lookup("Thing");
	ASSERT_TRUE(thing);
	EXPECT_FALSE(thing.has<Probe>());
	EXPECT_TRUE(thing.has<Marker>());
}

TEST(LevelLoading, ASecondSiblingWithTheSameNameIsSkippedInsteadOfAbortingFlecs) {
	flecs::world world;
	world.import<engine::level::LevelModule>();
	const auto root = world.entity("Root");

	engine::level::LoadLevelFromSource(
		world,
		R"({"entities": [{"name": "Twin"}, {"name": "Twin"}, {"name": "Other"}]})",
		root
	);

	int children = 0;
	root.children([&](flecs::entity) { ++children; });
	EXPECT_EQ(children, 2);
}

// Captures what the default logger writes for one test, then restores the previous logger.
class ScopedDefaultLogger {
public:
	ScopedDefaultLogger() : previous_(spdlog::default_logger()) {
		const auto sink = std::make_shared<spdlog::sinks::ostream_sink_st>(out_);
		spdlog::set_default_logger(std::make_shared<spdlog::logger>("default", sink));
	}
	~ScopedDefaultLogger() { spdlog::set_default_logger(previous_); }

	ScopedDefaultLogger(const ScopedDefaultLogger&) = delete;
	ScopedDefaultLogger& operator=(const ScopedDefaultLogger&) = delete;
	ScopedDefaultLogger(ScopedDefaultLogger&&) = delete;
	ScopedDefaultLogger& operator=(ScopedDefaultLogger&&) = delete;

	[[nodiscard]] std::string Output() const { return out_.str(); }

private:
	std::shared_ptr<spdlog::logger> previous_;
	std::ostringstream out_;
};

TEST(LevelLoading, ALevelThatReferencesItselfLoadsTheRestAndLogsAnError) {
	const test_support::TempDirectory tree{"level_file_ref_self"};
	tree.Write("level.json", R"({"entities": [{"name": "Before"}, "@file:level.json", {"name": "After"}]})");
	flecs::world world;
	world.import<engine::level::LevelModule>();
	const ScopedDefaultLogger log;

	engine::level::LoadLevel(world, tree.Path("level.json"));

	EXPECT_TRUE(world.lookup("Before"));
	EXPECT_TRUE(world.lookup("After"));
	EXPECT_NE(log.Output().find("cycle"), std::string::npos);
}

TEST(LevelLoading, ATwoFileReferenceCycleLoadsEachFileOnceAndLogsAnError) {
	const test_support::TempDirectory tree{"level_file_ref_pair"};
	tree.Write("level.json", R"({"entities": ["@file:a.json"]})");
	tree.Write("a.json", R"({"name": "A", "children": ["@file:b.json"]})");
	tree.Write("b.json", R"({"name": "B", "children": ["@file:a.json"]})");
	flecs::world world;
	world.import<engine::level::LevelModule>();
	const ScopedDefaultLogger log;

	const int count = engine::level::LoadLevel(world, tree.Path("level.json"));

	EXPECT_EQ(count, 1);
	const auto a = world.lookup("A");
	ASSERT_TRUE(a);
	EXPECT_TRUE(world.lookup("A::B"));
	EXPECT_FALSE(world.lookup("A::B::A"));
	EXPECT_NE(log.Output().find("cycle"), std::string::npos);
}

TEST(LevelLoading, TheSameEntityFileReferencedTwiceSideBySideIsNotACycle) {
	const test_support::TempDirectory tree{"level_file_ref_twice"};
	tree.Write("level.json", R"({"entities": ["@file:leaf.json", "@file:leaf.json"]})");
	tree.Write("leaf.json", R"({"components": {}})");
	flecs::world world;
	world.import<engine::level::LevelModule>();
	const ScopedDefaultLogger log;

	EXPECT_EQ(engine::level::LoadLevel(world, tree.Path("level.json")), 2);
	EXPECT_EQ(log.Output().find("cycle"), std::string::npos);
}

} // namespace
