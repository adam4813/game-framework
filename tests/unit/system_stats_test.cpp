#include <filesystem>
#include <fstream>
#include <ranges>
#include <string>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "temp_directory.hpp"

using engine::profiling::BeginSample;
using engine::profiling::ClassifyWindow;
using engine::profiling::EndSample;
using engine::profiling::SampleSystem;
using engine::profiling::SampleWindow;
using engine::profiling::Severity;
using engine::profiling::StatsTelemetry;
using engine::profiling::SystemStats;

namespace {

constexpr uint64_t kSystem = 42;

SampleWindow WindowOf(const std::initializer_list<float> values) {
	SampleWindow window;
	for (const float value : values) {
		window.Push(value, values.size());
	}
	return window;
}

// Start a sample at world frame `frame`, with no world time spent.
void Begin(SystemStats& stats, const int64_t frame) { BeginSample(stats, {.frame_count = frame}); }

TEST(SampleWindow, KeepsTheLastSamplesOldestFirstFromOffset) {
	SampleWindow window;
	for (const float value : {1.0f, 2.0f, 3.0f, 4.0f, 5.0f}) {
		window.Push(value, 3);
	}

	ASSERT_EQ(window.values.size(), 3u);
	const size_t oldest = window.Offset();
	EXPECT_FLOAT_EQ(window.values[oldest], 3.0f);
	EXPECT_FLOAT_EQ(window.values[(oldest + 2) % 3], 5.0f);
	EXPECT_DOUBLE_EQ(window.Average(), 4.0);
	EXPECT_DOUBLE_EQ(window.Max(), 5.0);
}

TEST(SampleWindow, ChangingItsSizeStartsOver) {
	SampleWindow window = WindowOf({1.0f, 2.0f});
	window.Push(7.0f, 5);

	ASSERT_EQ(window.values.size(), 1u);
	EXPECT_FLOAT_EQ(window.values[0], 7.0f);
}

TEST(SystemStatsSampling, FirstSampleOfASystemIsZeroNotTheTimeSinceStartup) {
	SystemStats stats;
	Begin(stats, 100);
	SampleSystem(stats, kSystem, 12.0, 0.0, 0.0); // 12 s spent before sampling began

	EXPECT_DOUBLE_EQ(stats.systems.at(kSystem).avg_ms, 0.0);
}

TEST(SystemStatsSampling, DeltaIsSpreadOverTheFramesTheSampleSpans) {
	SystemStats stats;
	stats.average_window = 1;
	Begin(stats, 100);
	SampleSystem(stats, kSystem, 1.0, 0.0, 0.0);

	Begin(stats, 105);                              // 5 frames later
	SampleSystem(stats, kSystem, 1.010, 64.0, 2.0); // 10 ms more

	const auto& timing = stats.systems.at(kSystem);
	EXPECT_NEAR(timing.avg_ms, 2.0, 1e-4); // 10 ms over 5 frames
	EXPECT_DOUBLE_EQ(timing.entities, 64.0);
	EXPECT_DOUBLE_EQ(timing.tables, 2.0);
}

TEST(SystemStatsSampling, ShownTimeIsTheAverageOfTheRollingWindow) {
	SystemStats stats;
	stats.average_window = 3;
	double total = 0.0;
	int64_t frame = 1;
	Begin(stats, frame);
	SampleSystem(stats, kSystem, total, 0.0, 0.0); // seeds; pushes a 0 ms sample
	for (const double ms : {3.0, 3.0, 3.0, 9.0}) { // one frame each
		total += ms / 1000.0;
		Begin(stats, ++frame);
		SampleSystem(stats, kSystem, total, 0.0, 0.0);
	}

	EXPECT_NEAR(stats.systems.at(kSystem).avg_ms, 5.0, 1e-4); // (3 + 3 + 9) / 3: the seed and first 3 fell out
}

TEST(SystemStatsSampling, SystemsMissingFromASampleAreDropped) {
	SystemStats stats;
	Begin(stats, 1);
	SampleSystem(stats, 1, 0.0, 0.0, 0.0);
	SampleSystem(stats, 2, 0.0, 0.0, 0.0);
	EndSample(stats);

	Begin(stats, 2);
	SampleSystem(stats, 1, 0.0, 0.0, 0.0); // system 2 was destroyed with its scene
	EndSample(stats);

	EXPECT_TRUE(stats.systems.contains(1));
	EXPECT_FALSE(stats.systems.contains(2));
}

TEST(SystemStatsSeverity, FlatTimingIsSteady) {
	EXPECT_EQ(ClassifyWindow(WindowOf({1.0f, 1.0f, 1.0f, 1.0f})), Severity::Steady);
}

TEST(SystemStatsSeverity, OneSampleOverThreeTimesTheAverageIsASpike) {
	// Average 2.8 ms, peak 10 ms.
	EXPECT_EQ(ClassifyWindow(WindowOf({1.0f, 1.0f, 1.0f, 1.0f, 10.0f})), Severity::Spiking);
}

TEST(SystemStatsSeverity, NoisyTimingWithoutASpikeIsVariable) {
	// Average 2.5 ms, standard deviation 1.5 ms: over half the average, and the 4 ms peak is under 3x.
	EXPECT_EQ(ClassifyWindow(WindowOf({1.0f, 4.0f, 1.0f, 4.0f})), Severity::Variable);
}

TEST(SystemStatsSeverity, SubMillisecondJitterIsSteady) {
	EXPECT_EQ(ClassifyWindow(WindowOf({0.001f, 0.04f, 0.001f, 0.001f})), Severity::Steady);
	EXPECT_EQ(ClassifyWindow(WindowOf({5.0f})), Severity::Steady) << "one sample has no spread";
}

TEST(SystemStatsWorld, FirstSampleOnlySeedsTheTotals) {
	SystemStats stats;
	BeginSample(
		stats,
		{.frame_count = 600, .frame_s = 10.0, .system_s = 6.0, .merge_s = 2.0, .emit_s = 1.0, .observers_ran = 1000}
	);

	EXPECT_DOUBLE_EQ(stats.world.frame.ms, 0.0) << "ten seconds before sampling began isn't one frame";
	EXPECT_DOUBLE_EQ(stats.world.merge.ms, 0.0);
	EXPECT_EQ(stats.world.observers_ran, 0);
}

TEST(SystemStatsWorld, LaterSamplesArePerFrameMsSinceTheLast) {
	SystemStats stats;
	BeginSample(
		stats,
		{.frame_count = 600, .frame_s = 10.0, .system_s = 6.0, .merge_s = 2.0, .emit_s = 1.0, .observers_ran = 1000}
	);
	BeginSample(
		stats,
		{.frame_count = 605,
		 .frame_s = 10.080,     // 80 ms over 5 frames
		 .system_s = 6.050,     // 50 ms
		 .merge_s = 2.480,      // 480 ms: one 96 ms merge spike a frame
		 .emit_s = 1.005,       // 5 ms
		 .observers_ran = 7170} // 6170 runs over 5 frames
	);

	EXPECT_NEAR(stats.world.frame.ms, 16.0, 1e-6);
	EXPECT_NEAR(stats.world.system.ms, 10.0, 1e-6);
	EXPECT_NEAR(stats.world.merge.ms, 96.0, 1e-6);
	EXPECT_NEAR(stats.world.emit.ms, 1.0, 1e-6);
	EXPECT_EQ(stats.world.observers_ran, 1234);
	EXPECT_EQ(stats.world.merge.history.values.size(), 2u) << "the graph holds both samples";
}

// The sampler runs without any panel: recording telemetry alone keeps it going, and each sample writes a line per
// system in the format tools/stats-viewer.html reads.
TEST(SystemStatsSampler, RecordsTelemetryWithNoPanelOpen) {
	const test_support::TempDirectory dir{"system_stats_test"};
	std::filesystem::create_directories(dir.Path());
	const std::filesystem::path path = dir.Path() / "stats.jsonl";
	{
		test_support::EngineWorld engine;
		flecs::world& world = engine.World();
		if (!engine::profiling::IsTracing()) {
			engine.Step(20);
			EXPECT_EQ(world.get<SystemStats>().sample, 0) << "nothing reads the stats, so nothing is sampled";
		}

		auto& telemetry = world.get_mut<StatsTelemetry>();
		telemetry.path = path.string();
		engine::profiling::SetTelemetryRecording(telemetry, true);
		engine.Step(20);

		const auto& stats = world.get<SystemStats>();
		EXPECT_GE(stats.sample, 3);
		bool found_sampler = false;
		for (const auto& timing : stats.systems | std::views::values) {
			found_sampler = found_sampler || timing.name == "SystemStatsSample";
		}
		EXPECT_TRUE(found_sampler) << "systems carry their names for the panel and the telemetry";
	}

	std::ifstream file(path);
	std::string line;
	ASSERT_TRUE(std::getline(file, line));
	for (const char* key : {"\"frame\":", "\"t\":", "\"system\":\"", "\"ms\":", "\"entities\":", "\"tables\":"}) {
		EXPECT_NE(line.find(key), std::string::npos) << key << " missing from " << line;
	}
	file.close(); // or Windows couldn't remove the directory
}

} // namespace
