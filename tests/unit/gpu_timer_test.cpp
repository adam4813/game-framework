// gfx::GpuTimer on Dawn's Null device (the WebGPU build only): pass times come back Frames later, with the passes'
// names, without the Frame ever waiting; at most 3 Frames are on their way; and without timestamp-query nothing is
// timed and nothing fails. The Null device keeps no real clock, so the times themselves aren't checked.

#include <optional>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"

using engine::gfx::Gpu;
using engine::gfx::GpuTimer;

namespace {

constexpr int kMaxWaits = 1000; // ProcessEvents calls before a test gives up on a readback

// A GPU on Dawn's Null backend, with `timestamp-query` when `timestamps` and the adapter offers it.
std::optional<Gpu> NullGpu(const bool timestamps) {
	Gpu gpu;
	gpu.instance = wgpu::CreateInstance();
	const wgpu::RequestAdapterOptions options{.backendType = wgpu::BackendType::Null};
	gpu.instance.RequestAdapter(
		&options,
		wgpu::CallbackMode::AllowProcessEvents,
		[&](wgpu::RequestAdapterStatus, wgpu::Adapter adapter, wgpu::StringView) { gpu.adapter = std::move(adapter); }
	);
	for (int i = 0; i < kMaxWaits && !gpu.adapter; ++i) {
		gpu.instance.ProcessEvents();
	}
	if (!gpu.adapter) {
		return std::nullopt;
	}
	const wgpu::FeatureName timestamp_query = wgpu::FeatureName::TimestampQuery;
	wgpu::DeviceDescriptor descriptor;
	if (timestamps && gpu.adapter.HasFeature(timestamp_query)) {
		descriptor.requiredFeatureCount = 1;
		descriptor.requiredFeatures = &timestamp_query;
	}
	gpu.adapter.RequestDevice(
		&descriptor,
		wgpu::CallbackMode::AllowProcessEvents,
		[&](wgpu::RequestDeviceStatus, wgpu::Device device, wgpu::StringView) { gpu.device = std::move(device); }
	);
	for (int i = 0; i < kMaxWaits && !gpu.device; ++i) {
		gpu.instance.ProcessEvents();
	}
	if (!gpu.device) {
		return std::nullopt;
	}
	gpu.queue = gpu.device.GetQueue();
	return gpu;
}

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
	for (int i = 0; i < kMaxWaits && times.empty(); ++i) {
		gpu->instance.ProcessEvents();
		const auto latest = timer.TakeLatest();
		times.assign(latest.begin(), latest.end());
	}

	ASSERT_EQ(times.size(), 2U);
	EXPECT_EQ(times[0].pass, "opaque");
	EXPECT_EQ(times[1].pass, "ui");
	EXPECT_GE(times[0].ms, 0.0);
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
