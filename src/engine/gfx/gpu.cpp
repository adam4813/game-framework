#include "gpu.hpp"

#include <cstdlib>
#include <format>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#include "startup/adapter_choice.hpp"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// windows.h first: dxgi1_4.h needs its types.
#include <dxgi1_4.h>
#include <wrl/client.h>
#endif

namespace engine::gfx {

namespace {

using StartResult = std::expected<Gpu, GpuStartError>;

#if defined(__EMSCRIPTEN__)

EM_JS_DEPS(engine_gfx_gpu, "$stringToNewUTF8");

// The device the page's tools/wasm_webgpu.js asked for, made a child of `instance` so the instance's ProcessEvents runs
// its callbacks. The page set its error and loss handlers. Null if the page has none.
EM_JS(WGPUDevice, ImportPageDevice, (WGPUInstance instance), {
	const device = Module["webgpuDevice"];
	return device ? WebGPU.importJsDevice(device, instance) : 0;
});

// The page's adapter as the browser names it (vendor and architecture), malloc'd. The browser gives no device name.
EM_JS(char*, PageAdapterName, (), {
	const info = Module["webgpuAdapterInfo"] || {};
	return stringToNewUTF8([ info["vendor"], info["architecture"] ].filter(Boolean).join(" "));
});

// Takes a string an EM_JS function malloc'd, or null for none.
std::optional<std::string> TakeString(char* text) {
	if (text == nullptr) {
		return std::nullopt;
	}
	std::string taken = text;
	std::free(text);
	return taken;
}

// Why the page's device was lost (tools/wasm_webgpu.js), malloc'd, or null while it works.
EM_JS(char*, PageDeviceLost, (), {
	const lost = Module["webgpuLost"];
	return lost === undefined ? 0 : stringToNewUTF8(lost);
});

EM_JS(void, DestroyPageDevice, (), {
	const device = Module["webgpuDevice"];
	if (device) {
		device.destroy();
	}
});

// Where the page's request for a new device stands, starting one when none is in flight: null while it waits, "" when
// the new device is Module.webgpuDevice, else why there is none (malloc'd).
EM_JS(char*, PollPageRestart, (), {
	const result = Module["restartWebGpu"]();
	return result === undefined ? 0 : stringToNewUTF8(result);
});

StartResult Start(const GpuStartOptions&) {
	Gpu gpu;
	gpu.instance = wgpu::CreateInstance();
	WGPUDevice device = ImportPageDevice(gpu.instance.Get());
	if (device == nullptr) {
		return std::unexpected(
			GpuStartError{.kind = GpuStartError::Kind::NoDevice, .reason = "the page has no WebGPU device"}
		);
	}
	gpu.device = wgpu::Device::Acquire(device);
	gpu.adapter_name = TakeString(PageAdapterName()).value_or("");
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

#if defined(_WIN32)
// webgpu.h's request for the D3D adapter with a given LUID (WGPUSType_RequestAdapterOptionsLUID): a chained C struct,
// laid out as Dawn reads it. The C API can't enumerate adapters, so this is how WARP is asked for.
struct AdapterLuidOption : wgpu::ChainedStruct {
	LUID luid{};
};

std::optional<LUID> WarpLuid() {
	Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
	Microsoft::WRL::ComPtr<IDXGIAdapter> warp;
	DXGI_ADAPTER_DESC description{};
	// The IIDs by name (dxguid), not IID_PPV_ARGS, whose __uuidof is a compiler extension.
	if (FAILED(CreateDXGIFactory2(0, IID_IDXGIFactory4, reinterpret_cast<void**>(factory.GetAddressOf())))
		|| FAILED(factory->EnumWarpAdapter(IID_IDXGIAdapter, reinterpret_cast<void**>(warp.GetAddressOf())))
		|| FAILED(warp->GetDesc(&description))) {
		return std::nullopt;
	}
	return description.AdapterLuid;
}
#endif

// The backend's name for the log line saying which one Dawn picked. Backend types appear in this file only (gfx's device
// start-up): here, in ToGpuBackend for the adapter choice, and in RequestSoftwareAdapter.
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

GpuBackend ToGpuBackend(const wgpu::BackendType type) {
	switch (type) {
	case wgpu::BackendType::D3D12: return GpuBackend::D3D12;
	case wgpu::BackendType::Vulkan: return GpuBackend::Vulkan;
	case wgpu::BackendType::Metal: return GpuBackend::Metal;
	default: return GpuBackend::Other;
	}
}

// Dawn's adapter for `options`, waiting for it, or Dawn's reason when it has none.
std::expected<wgpu::Adapter, std::string>
RequestAdapter(const wgpu::Instance& instance, const wgpu::RequestAdapterOptions& options) {
	wgpu::Adapter found;
	std::string error;
	bool done = false;
	instance.RequestAdapter(
		&options,
		wgpu::CallbackMode::AllowProcessEvents,
		[&](const wgpu::RequestAdapterStatus status, wgpu::Adapter adapter, const wgpu::StringView message) {
			done = true;
			if (status == wgpu::RequestAdapterStatus::Success) {
				found = std::move(adapter);
			}
			else {
				error = Text(message);
			}
		}
	);
	while (!done) {
		instance.ProcessEvents();
	}
	if (!found) {
		return std::unexpected(std::move(error));
	}
	return found;
}

AdapterCandidate Describe(const wgpu::Adapter& adapter) {
	wgpu::AdapterInfo info;
	adapter.GetInfo(&info);
	return {
		.backend = ToGpuBackend(info.backendType),
		.cpu = info.adapterType == wgpu::AdapterType::CPU,
		.vendor_id = info.vendorID,
		.device_id = info.deviceID,
		.name = std::string(Text(info.device)),
	};
}

// The adapter to start on: the high-performance one if it is a hardware GPU, else the software one if it is WARP or
// lavapipe and the player agrees. Sets the Gpu's adapter, its name and whether it is software.
std::expected<void, GpuStartError> PickAdapter(Gpu& gpu, const GpuStartOptions& options) {
	// Side by side: ChooseAdapter reads the descriptions, and its index picks the adapter.
	std::vector<wgpu::Adapter> adapters;
	std::vector<AdapterCandidate> candidates;
	std::string hardware_error = "hardware GPUs were left out";
	if (options.hardware) {
		const wgpu::RequestAdapterOptions request{.powerPreference = wgpu::PowerPreference::HighPerformance};
		if (auto adapter = RequestAdapter(gpu.instance, request)) {
			hardware_error.clear();
			candidates.push_back(Describe(*adapter));
			adapters.push_back(*std::move(adapter));
		}
		else {
			hardware_error = std::move(adapter.error());
		}
	}
	std::string software_error;
	if (auto adapter = RequestSoftwareAdapter(gpu.instance)) {
		candidates.push_back(Describe(*adapter));
		adapters.push_back(*std::move(adapter));
	}
	else {
		software_error = std::move(adapter.error());
	}

	const AdapterChoice choice = ChooseAdapter(candidates);
	if (choice.kind == AdapterChoice::Kind::None) {
		std::string reason = candidates.empty()
								 ? std::format("{}; {}", hardware_error, software_error)
								 : std::format("only {}, which runs on the CPU", candidates.front().name);
		return std::unexpected(GpuStartError{.kind = GpuStartError::Kind::NoAdapter, .reason = std::move(reason)});
	}
	const AdapterCandidate& picked = candidates[choice.index];
	if (choice.kind == AdapterChoice::Kind::Software) {
		const std::string reason = hardware_error.empty()
									   ? std::format("only {} was found, which runs on the CPU", picked.name)
									   : hardware_error;
		if (options.run_on_software && !options.run_on_software(reason)) {
			return std::unexpected(GpuStartError{.kind = GpuStartError::Kind::Declined, .reason = reason});
		}
		spdlog::warn("Running on {}, a software adapter, so the game will be slow: {}", picked.name, reason);
		gpu.software = true;
	}
	gpu.adapter = adapters[choice.index];
	gpu.adapter_name = picked.name;
	return {};
}

StartResult Start(const GpuStartOptions& options) {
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
		return std::unexpected(
			GpuStartError{.kind = GpuStartError::Kind::NoAdapter, .reason = "Dawn made no instance"}
		);
	}
	if (auto picked = PickAdapter(gpu, options); !picked) {
		return std::unexpected(std::move(picked.error()));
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
	// Shared with the callback, which can run after this Gpu and its copies are gone: the device lives as long as
	// anything made on it.
	gpu.loss = std::make_shared<DeviceLoss>();
	descriptor.SetDeviceLostCallback(
		wgpu::CallbackMode::AllowSpontaneous,
		[loss = gpu.loss](const wgpu::Device&, const wgpu::DeviceLostReason reason, const wgpu::StringView message) {
			// Destroyed and CallbackCancelled are the device closing at shutdown: no loss.
			if (reason != wgpu::DeviceLostReason::Destroyed && reason != wgpu::DeviceLostReason::CallbackCancelled) {
				// The first line: Dawn follows it with where it was raised and the backend's own messages.
				const std::string_view text = Text(message).substr(0, Text(message).find('\n'));
				loss->Report(text.empty() ? std::string("Dawn gave no reason") : std::string(text));
			}
		}
	);
	std::string error;
	bool done = false;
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
		return std::unexpected(
			GpuStartError{.kind = GpuStartError::Kind::NoDevice, .reason = "no GPU device: " + error}
		);
	}
	return gpu;
}

#endif

} // namespace

#if !defined(__EMSCRIPTEN__)
std::expected<wgpu::Adapter, std::string> RequestSoftwareAdapter(const wgpu::Instance& instance) {
#if defined(_WIN32)
	const std::optional<LUID> warp = WarpLuid();
	if (!warp) {
		return std::unexpected("DXGI has no WARP adapter");
	}
	AdapterLuidOption luid;
	luid.sType = static_cast<wgpu::SType>(WGPUSType_RequestAdapterOptionsLUID);
	luid.luid = *warp;
	const wgpu::RequestAdapterOptions options{.nextInChain = &luid, .backendType = wgpu::BackendType::D3D12};
#else
	const wgpu::RequestAdapterOptions options{.forceFallbackAdapter = true, .backendType = wgpu::BackendType::Vulkan};
#endif
	return RequestAdapter(instance, options);
}
#endif

std::expected<Gpu, GpuStartError> StartGpu(const GpuStartOptions& options) {
	auto gpu = Start(options);
	if (gpu) {
		gpu->queue = gpu->device.GetQueue();
	}
	return gpu;
}

std::expected<std::optional<Gpu>, GpuStartError> RestartGpu(const GpuStartOptions& options) {
#if defined(__EMSCRIPTEN__)
	const std::optional<std::string> poll = TakeString(PollPageRestart());
	if (!poll) {
		return std::optional<Gpu>{};
	}
	if (!poll->empty()) {
		return std::unexpected(GpuStartError{.kind = GpuStartError::Kind::NoDevice, .reason = *poll});
	}
#endif
	auto gpu = StartGpu(options);
	if (!gpu) {
		return std::unexpected(std::move(gpu.error()));
	}
	return std::optional<Gpu>(*std::move(gpu));
}

std::optional<std::string> DeviceLostReason([[maybe_unused]] const Gpu& gpu) {
#if defined(__EMSCRIPTEN__)
	return TakeString(PageDeviceLost());
#else
	return gpu.loss ? gpu.loss->Reason() : std::nullopt;
#endif
}

void ForceDeviceLoss([[maybe_unused]] const Gpu& gpu) {
#if defined(__EMSCRIPTEN__)
	DestroyPageDevice();
#else
	gpu.device.ForceLoss(wgpu::DeviceLostReason::Unknown, "lost on purpose by the device-loss drill");
#endif
}

void DeviceLoss::Report(std::string reason) {
	const std::scoped_lock lock(mutex_);
	reason_ = std::move(reason);
}

std::optional<std::string> DeviceLoss::Reason() const {
	const std::scoped_lock lock(mutex_);
	return reason_;
}

} // namespace engine::gfx
