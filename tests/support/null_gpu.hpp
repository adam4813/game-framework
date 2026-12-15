#pragma once

// A gfx::Gpu on Dawn's Null backend, for tests of the WebGPU build that create GPU objects without drawing anything:
// it validates and compiles as a real device does, with WebGPU's core limits, but runs nothing.

#include <optional>
#include <utility>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gpu.hpp"

namespace engine::test {

inline constexpr int kMaxGpuWaits = 1000; // ProcessEvents calls before a test gives up on a callback

// The Null device, with `timestamp-query` when `timestamps` and the adapter offers it, or nothing when Dawn has none.
inline std::optional<gfx::Gpu> NullGpu(const bool timestamps = false) {
	gfx::Gpu gpu;
	gpu.instance = wgpu::CreateInstance();
	const wgpu::RequestAdapterOptions options{.backendType = wgpu::BackendType::Null};
	gpu.instance.RequestAdapter(
		&options,
		wgpu::CallbackMode::AllowProcessEvents,
		[&](wgpu::RequestAdapterStatus, wgpu::Adapter adapter, wgpu::StringView) { gpu.adapter = std::move(adapter); }
	);
	for (int i = 0; i < kMaxGpuWaits && !gpu.adapter; ++i) {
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
	for (int i = 0; i < kMaxGpuWaits && !gpu.device; ++i) {
		gpu.instance.ProcessEvents();
	}
	if (!gpu.device) {
		return std::nullopt;
	}
	gpu.queue = gpu.device.GetQueue();
	return gpu;
}

} // namespace engine::test
