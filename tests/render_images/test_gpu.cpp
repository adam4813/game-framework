#include "test_gpu.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <optional>
#include <utility>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

#include "engine/gfx/gfx.hpp"

namespace render_images {

namespace {

// The IDs each software adapter reports (vendor, device): WARP's and lavapipe's are the ones the game offers to run on
// (engine/gfx/startup/adapter_choice.hpp); SwiftShader the tests' only. On the web Chrome gives strings only:
// SwiftShader is vendor "google", architecture "swiftshader".
using engine::gfx::kLavapipeDevice;
using engine::gfx::kMesaVendor;
using engine::gfx::kWarpDevice;
using engine::gfx::kWarpVendor;
constexpr uint32_t kSwiftShaderVendor = 0x1AE0; // Google
constexpr uint32_t kSwiftShaderDevice = 0xC0DE;

#if defined(__EMSCRIPTEN__)

EM_JS_DEPS(render_images_test_gpu, "$stringToNewUTF8");

EM_JS(int, PageErrorCount, (), { return Module["webgpuErrors"] || 0; });
EM_JS(char*, PageAdapterField, (int architecture), {
	const info = Module["webgpuAdapterInfo"] || {};
	return stringToNewUTF8(architecture ? info["architecture"] || "" : info["vendor"] || "");
});

std::string TakeString(char* text) {
	std::string copy = text != nullptr ? text : "";
	free(text);
	return copy;
}

std::expected<TestGpu, std::string> Start(const AdapterKind kind) {
	// The page asked for the device before main (tools/wasm_webgpu.js); Chrome's flags pick the adapter.
	auto gpu = engine::gfx::StartGpu();
	if (!gpu) {
		return std::unexpected(gpu.error().reason);
	}
	TestGpu test{.gpu = *std::move(gpu), .kind = kind};
	test.identity.vendor = TakeString(PageAdapterField(0));
	test.identity.architecture = TakeString(PageAdapterField(1));
	test.identity.description = test.identity.vendor + " " + test.identity.architecture;
	return test;
}

#else

std::atomic<int> g_errors{0};

std::string_view Text(const wgpu::StringView text) {
	if (text.data == nullptr) {
		return {};
	}
	return text.length == wgpu::kStrlen ? std::string_view(text.data) : std::string_view(text.data, text.length);
}

// lavapipe is picked by making it the only Vulkan driver the loader sees, unless the caller already chose one.
void OnlyLavapipe() {
#if defined(__linux__)
	if (std::getenv("VK_DRIVER_FILES") != nullptr || std::getenv("VK_ICD_FILENAMES") != nullptr) {
		return;
	}
	std::error_code error;
	for (const auto& entry : std::filesystem::directory_iterator("/usr/share/vulkan/icd.d", error)) {
		if (entry.path().filename().string().starts_with("lvp_icd")) {
			setenv("VK_DRIVER_FILES", entry.path().c_str(), 1);
			return;
		}
	}
#endif
}

std::expected<TestGpu, std::string> Start(const AdapterKind kind) {
	TestGpu test{.kind = kind};
	engine::gfx::Gpu& gpu = test.gpu;
	wgpu::RequestAdapterOptions options{.powerPreference = wgpu::PowerPreference::HighPerformance};
	switch (kind) {
	case AdapterKind::Warp:
#if !defined(_WIN32)
		return std::unexpected("WARP is Windows only");
#else
		break;
#endif
	case AdapterKind::Lavapipe:
		OnlyLavapipe();
		options.backendType = wgpu::BackendType::Vulkan;
		break;
	case AdapterKind::SwiftShader: options.backendType = wgpu::BackendType::Vulkan; break;
	case AdapterKind::Gpu: break;
	}

	gpu.instance = wgpu::CreateInstance();
	bool done = false;
	std::string error;
	if (kind == AdapterKind::Warp) {
		// WARP by its LUID, as the game asks for it.
		if (auto warp = engine::gfx::RequestSoftwareAdapter(gpu.instance)) {
			gpu.adapter = *std::move(warp);
		}
		else {
			error = std::move(warp.error());
		}
	}
	else {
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
		WaitFor(gpu, done);
	}
	if (!gpu.adapter) {
		return std::unexpected(std::format("no {} adapter: {}", AdapterName(kind), error));
	}
	wgpu::AdapterInfo info;
	gpu.adapter.GetInfo(&info);
	test.identity = {
		.vendor_id = info.vendorID,
		.device_id = info.deviceID,
		.vendor = std::string(Text(info.vendor)),
		.architecture = std::string(Text(info.architecture)),
		.description = std::format("{} ({})", Text(info.device), Text(info.description)),
	};

	wgpu::DeviceDescriptor descriptor;
	descriptor.SetUncapturedErrorCallback([](const wgpu::Device&, wgpu::ErrorType, const wgpu::StringView message) {
		++g_errors;
		std::fprintf(stderr, "WebGPU error: %.*s\n", static_cast<int>(Text(message).size()), Text(message).data());
	});
	const wgpu::FeatureName timestamps = wgpu::FeatureName::TimestampQuery; // for the Renderer's GpuTimer
	if (gpu.adapter.HasFeature(timestamps)) {
		descriptor.requiredFeatureCount = 1;
		descriptor.requiredFeatures = &timestamps;
	}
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
	WaitFor(gpu, done);
	if (!gpu.device) {
		return std::unexpected(std::format("no device on {}: {}", test.identity.description, error));
	}
	gpu.queue = gpu.device.GetQueue();
	return test;
}

#endif

} // namespace

std::string_view AdapterName(const AdapterKind kind) {
	switch (kind) {
	case AdapterKind::Warp: return "warp";
	case AdapterKind::Lavapipe: return "lavapipe";
	case AdapterKind::SwiftShader: return "swiftshader";
	case AdapterKind::Gpu: return "gpu";
	}
	return "gpu";
}

std::optional<AdapterKind> ParseAdapter(const std::string_view name) {
	for (const AdapterKind kind :
		 {AdapterKind::Warp, AdapterKind::Lavapipe, AdapterKind::SwiftShader, AdapterKind::Gpu}) {
		if (name == AdapterName(kind)) {
			return kind;
		}
	}
	return std::nullopt;
}

AdapterKind DefaultAdapter() {
#if defined(__EMSCRIPTEN__)
	return AdapterKind::SwiftShader;
#elif defined(_WIN32)
	return AdapterKind::Warp;
#elif defined(__APPLE__)
	return AdapterKind::Gpu; // Metal has no software adapter
#else
	return AdapterKind::Lavapipe;
#endif
}

bool IsAdapter(const AdapterKind kind, const AdapterIdentity& identity) {
	switch (kind) {
	case AdapterKind::Warp: return identity.vendor_id == kWarpVendor && identity.device_id == kWarpDevice;
	case AdapterKind::Lavapipe: return identity.vendor_id == kMesaVendor && identity.device_id == kLavapipeDevice;
	case AdapterKind::SwiftShader:
		if (identity.vendor_id != 0) {
			return identity.vendor_id == kSwiftShaderVendor && identity.device_id == kSwiftShaderDevice;
		}
		return identity.vendor == "google" && identity.architecture == "swiftshader";
	case AdapterKind::Gpu: return true;
	}
	return false;
}

std::expected<TestGpu, std::string> StartTestGpu(const AdapterKind kind) {
	auto test = Start(kind);
	if (test && !IsAdapter(kind, test->identity)) {
		return std::unexpected(
			std::format(
				"asked for {}, got {} (vendor {:#06x} device {:#06x}, \"{}\" \"{}\")",
				AdapterName(kind),
				test->identity.description,
				test->identity.vendor_id,
				test->identity.device_id,
				test->identity.vendor,
				test->identity.architecture
			)
		);
	}
	return test;
}

int ErrorCount() {
#if defined(__EMSCRIPTEN__)
	return PageErrorCount();
#else
	return g_errors.load();
#endif
}

void PumpGpu(const engine::gfx::Gpu& gpu) {
	gpu.instance.ProcessEvents();
#if defined(__EMSCRIPTEN__)
	emscripten_sleep(1);
#endif
}

bool WaitFor(const engine::gfx::Gpu& gpu, const bool& done) {
	const auto deadline = std::chrono::steady_clock::now() + kGpuTimeout;
	while (!done && std::chrono::steady_clock::now() < deadline) {
		PumpGpu(gpu);
	}
	return done;
}

} // namespace render_images
