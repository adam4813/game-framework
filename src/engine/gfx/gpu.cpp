#include "gpu.hpp"

#include <string_view>

#include <spdlog/spdlog.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

namespace engine::gfx {

namespace {

#if defined(__EMSCRIPTEN__)

// The device the page's tools/wasm_webgpu.js asked for, made a child of `instance` so the instance's ProcessEvents runs
// its callbacks. The page set its error and loss handlers. Null if the page has none.
EM_JS(WGPUDevice, ImportPageDevice, (WGPUInstance instance), {
	const device = Module["webgpuDevice"];
	return device ? WebGPU.importJsDevice(device, instance) : 0;
});

std::expected<Gpu, std::string> Start() {
	Gpu gpu;
	gpu.instance = wgpu::CreateInstance();
	WGPUDevice device = ImportPageDevice(gpu.instance.Get());
	if (device == nullptr) {
		return std::unexpected("the page has no WebGPU device");
	}
	gpu.device = wgpu::Device::Acquire(device);
	return gpu;
}

#else

std::string_view Text(const wgpu::StringView text) {
	if (text.data == nullptr) {
		return {};
	}
	return text.length == wgpu::kStrlen ? std::string_view(text.data) : std::string_view(text.data, text.length);
}

const char* ErrorName(const wgpu::ErrorType type) {
	switch (type) {
	case wgpu::ErrorType::Validation: return "validation";
	case wgpu::ErrorType::OutOfMemory: return "out of memory";
	case wgpu::ErrorType::Internal: return "internal";
	default: return "unknown";
	}
}

// The one place the engine names a backend: the log line saying which one Dawn picked.
const char* BackendName(const wgpu::BackendType type) {
	switch (type) {
	case wgpu::BackendType::Null: return "Null";
	case wgpu::BackendType::D3D11: return "Direct3D 11";
	case wgpu::BackendType::D3D12: return "Direct3D 12";
	case wgpu::BackendType::Metal: return "Metal";
	case wgpu::BackendType::Vulkan: return "Vulkan";
	case wgpu::BackendType::OpenGL: return "OpenGL";
	case wgpu::BackendType::OpenGLES: return "OpenGL ES";
	default: return "unknown";
	}
}

std::expected<Gpu, std::string> Start() {
	Gpu gpu;
	// Timed waits, so a Frame can wait for a pipeline its warm-up is still compiling rather than build it again.
	constexpr wgpu::InstanceFeatureName kTimedWaitAny = wgpu::InstanceFeatureName::TimedWaitAny;
	wgpu::InstanceDescriptor instance;
	if (wgpu::HasInstanceFeature(kTimedWaitAny)) {
		instance.requiredFeatureCount = 1;
		instance.requiredFeatures = &kTimedWaitAny;
		gpu.timed_wait = true;
	}
	gpu.instance = wgpu::CreateInstance(&instance);
	if (!gpu.instance) {
		return std::unexpected("Dawn made no instance");
	}

	std::string error;
	bool done = false;
	const wgpu::RequestAdapterOptions options{.powerPreference = wgpu::PowerPreference::HighPerformance};
	gpu.instance.RequestAdapter(
		&options,
		wgpu::CallbackMode::AllowProcessEvents,
		[&](const wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, const wgpu::StringView message) {
			done = true;
			if (status == wgpu::RequestAdapterStatus::Success) {
				gpu.adapter = std::move(adapter);
			}
			else {
				error = Text(message);
			}
		}
	);
	while (!done) {
		gpu.instance.ProcessEvents();
	}
	if (!gpu.adapter) {
		return std::unexpected("no GPU adapter: " + error);
	}

	wgpu::AdapterInfo info;
	gpu.adapter.GetInfo(&info);
	spdlog::info(
		"GPU: {} ({}, {}, {}), vendor {:#06x} device {:#06x}",
		Text(info.device),
		Text(info.description),
		BackendName(info.backendType),
		info.adapterType == wgpu::AdapterType::CPU ? "software" : "hardware",
		info.vendorID,
		info.deviceID
	);

	wgpu::DeviceDescriptor descriptor;
	// GPU time per pass (GpuTimer), where the adapter has it. Unrounded, unlike a browser's (100 us): pass costs are
	// judged on native Dawn.
	const wgpu::FeatureName timestamp_query = wgpu::FeatureName::TimestampQuery;
	const char* const unrounded_timestamps = "timestamp_quantization";
	wgpu::DawnTogglesDescriptor toggles;
	toggles.disabledToggleCount = 1;
	toggles.disabledToggles = &unrounded_timestamps;
	if (gpu.adapter.HasFeature(timestamp_query)) {
		descriptor.requiredFeatureCount = 1;
		descriptor.requiredFeatures = &timestamp_query;
		descriptor.nextInChain = &toggles;
	}
	descriptor.SetUncapturedErrorCallback(
		[](const wgpu::Device&, const wgpu::ErrorType type, const wgpu::StringView message) {
			spdlog::error("WebGPU {} error: {}", ErrorName(type), Text(message));
		}
	);
	descriptor.SetDeviceLostCallback(
		wgpu::CallbackMode::AllowSpontaneous,
		[](const wgpu::Device&, const wgpu::DeviceLostReason reason, const wgpu::StringView message) {
			// Destroyed and CallbackCancelled are the device closing at shutdown.
			if (reason != wgpu::DeviceLostReason::Destroyed && reason != wgpu::DeviceLostReason::CallbackCancelled) {
				spdlog::error("WebGPU device lost: {}", Text(message));
			}
		}
	);
	done = false;
	gpu.adapter.RequestDevice(
		&descriptor,
		wgpu::CallbackMode::AllowProcessEvents,
		[&](const wgpu::RequestDeviceStatus status, wgpu::Device device, const wgpu::StringView message) {
			done = true;
			if (status == wgpu::RequestDeviceStatus::Success) {
				gpu.device = std::move(device);
			}
			else {
				error = Text(message);
			}
		}
	);
	while (!done) {
		gpu.instance.ProcessEvents();
	}
	if (!gpu.device) {
		return std::unexpected("no GPU device: " + error);
	}
	return gpu;
}

#endif

} // namespace

std::expected<Gpu, std::string> StartGpu() {
	auto gpu = Start();
	if (gpu) {
		gpu->queue = gpu->device.GetQueue();
	}
	return gpu;
}

} // namespace engine::gfx
