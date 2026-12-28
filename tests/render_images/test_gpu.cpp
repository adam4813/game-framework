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
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// windows.h first: dxgi1_4.h needs its types.
#include <dxgi1_4.h>
#include <wrl/client.h>
#endif

namespace render_images {

namespace {

// The IDs each software adapter reports (vendor, device). lavapipe's vendor is Mesa's Vulkan vendor ID and its device
// ID 0. On the web Chrome gives strings only: SwiftShader is vendor "google", architecture "swiftshader".
constexpr uint32_t kWarpVendor = 0x1414; // Microsoft
constexpr uint32_t kWarpDevice = 0x008C; // Basic Render Driver
constexpr uint32_t kMesaVendor = 0x10005;
constexpr uint32_t kLavapipeDevice = 0;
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
		return std::unexpected(gpu.error());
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

// webgpu.h's request for the D3D adapter with a given LUID (WGPUSType_RequestAdapterOptionsLUID): a chained C struct,
// laid out as Dawn reads it. The C API can't enumerate adapters, so this is how WARP is asked for.
struct AdapterLuidOption : wgpu::ChainedStruct {
#if defined(_WIN32)
	LUID luid{};
#endif
};

#if defined(_WIN32)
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
	AdapterLuidOption luid;
	switch (kind) {
	case AdapterKind::Warp:
	{
#if defined(_WIN32)
		const auto warp = WarpLuid();
		if (!warp) {
			return std::unexpected("DXGI has no WARP adapter");
		}
		luid.sType = static_cast<wgpu::SType>(WGPUSType_RequestAdapterOptionsLUID);
		luid.luid = *warp;
		options.nextInChain = &luid;
		options.backendType = wgpu::BackendType::D3D12;
		break;
#else
		return std::unexpected("WARP is Windows only");
#endif
	}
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
