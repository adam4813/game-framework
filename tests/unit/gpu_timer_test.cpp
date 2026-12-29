// gfx::GpuTimer on Dawn's Null device: pass times come back Frames later, with the passes'
// names, without the Frame ever waiting; at most 3 Frames are on their way; and without timestamp-query nothing is
// timed and nothing fails. The Null device keeps no real clock, so the times themselves aren't checked.

#include <optional>
#include <set>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "null_gpu.hpp"

using engine::gfx::Gpu;
using engine::gfx::GpuTimer;

namespace {

using engine::test::kMaxGpuWaits;
using engine::test::NullGpu;

// Records and submits one Frame with a timed compute pass per name.
void SubmitFrame(const Gpu& gpu, GpuTimer& timer, const std::vector<std::string_view>& passes) {
	timer.BeginFrame();
	const wgpu::CommandEncoder encoder = gpu.device.CreateCommandEncoder();
	for (const auto pass : passes) {
		const wgpu::ComputePassDescriptor descriptor{.timestampWrites = timer.TimePass(pass)};
		encoder.BeginComputePass(&descriptor).End();
	}
	timer.Resolve(encoder);
	const wgpu::CommandBuffer commands = encoder.Finish();
	gpu.queue.Submit(1, &commands);
	timer.Submitted();
}

TEST(GpuTimer, TimesComeBackLaterNamedByPass) {
	auto gpu = NullGpu(true);
	if (!gpu || !gpu->device.HasFeature(wgpu::FeatureName::TimestampQuery)) {
		GTEST_SKIP() << "no Null device with timestamp-query";
	}
	GpuTimer timer(*gpu);
	ASSERT_TRUE(timer.Supported());

	SubmitFrame(*gpu, timer, {"opaque", "ui"});
	EXPECT_TRUE(timer.TakeLatest().empty()) << "the Frame never waits for its own times";

	std::vector<GpuTimer::PassTime> times;
	for (int i = 0; i < kMaxGpuWaits && times.empty(); ++i) {
		gpu->instance.ProcessEvents();
		const auto latest = timer.TakeLatest();
		times.assign(latest.begin(), latest.end());
	}

	ASSERT_EQ(times.size(), 2U);
	EXPECT_EQ(times[0].pass, "opaque");
	EXPECT_EQ(times[1].pass, "ui");
	EXPECT_GE(times[0].ms, 0.0);
}

TEST(GpuTimer, AGroupOfPassesIsTimedAsOne) {
	auto gpu = NullGpu(true);
	if (!gpu || !gpu->device.HasFeature(wgpu::FeatureName::TimestampQuery)) {
		GTEST_SKIP() << "no Null device with timestamp-query";
	}
	GpuTimer timer(*gpu);
	timer.BeginFrame();

	const auto* only = timer.TimePass("opaque");
	ASSERT_NE(only, nullptr);
	const auto* first = timer.TimePass("shadows", 0, 3);
	ASSERT_NE(first, nullptr);
	const wgpu::PassTimestampWrites begins = *first; // the next call replaces it
	EXPECT_EQ(timer.TimePass("shadows", 1, 3), nullptr);
	const auto* last = timer.TimePass("shadows", 2, 3);
	ASSERT_NE(last, nullptr);
	// Browsers reject a pass that leaves one of the two out, and drop the Frame.
	const std::set<uint32_t> indices{
		begins.beginningOfPassWriteIndex,
		begins.endOfPassWriteIndex,
		last->beginningOfPassWriteIndex,
		last->endOfPassWriteIndex,
	};
	EXPECT_EQ(indices.size(), 4U);
	EXPECT_FALSE(indices.contains(wgpu::kQuerySetIndexUndefined));

	// Past the most a Frame times, a whole group goes untimed: its end must not land on another row.
	for (uint32_t row = 2; row < GpuTimer::kMaxPasses; ++row) {
		EXPECT_NE(timer.TimePass("more"), nullptr);
	}
	EXPECT_EQ(timer.TimePass("bloom", 0, 2), nullptr);
	EXPECT_EQ(timer.TimePass("bloom", 1, 2), nullptr);
}

TEST(GpuTimer, AFourthFrameInFlightGoesUntimedRatherThanWait) {
	auto gpu = NullGpu(true);
	if (!gpu || !gpu->device.HasFeature(wgpu::FeatureName::TimestampQuery)) {
		GTEST_SKIP() << "no Null device with timestamp-query";
	}
	GpuTimer timer(*gpu);

	for (size_t i = 0; i < GpuTimer::kFramesInFlight; ++i) {
		SubmitFrame(*gpu, timer, {"opaque"}); // nothing reads them back: no ProcessEvents, no TakeLatest
	}
	timer.BeginFrame();

	EXPECT_EQ(timer.TimePass("opaque"), nullptr);
}

TEST(GpuTimer, WithoutTimestampQueryNothingIsTimed) {
	auto gpu = NullGpu(false);
	if (!gpu) {
		GTEST_SKIP() << "no Null device";
	}
	GpuTimer timer(*gpu);

	EXPECT_FALSE(timer.Supported());
	SubmitFrame(*gpu, timer, {"opaque"});
	for (int i = 0; i < 10; ++i) {
		gpu->instance.ProcessEvents();
	}
	timer.BeginFrame();
	EXPECT_EQ(timer.TimePass("opaque"), nullptr);
	EXPECT_TRUE(timer.TakeLatest().empty());
}

} // namespace
