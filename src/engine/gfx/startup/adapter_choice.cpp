#include "adapter_choice.hpp"

#include <algorithm>
#include <iterator>

namespace engine::gfx {

namespace {

// The IDs the offered software adapters report. lavapipe's vendor is Mesa's Vulkan vendor ID and its device ID 0.
constexpr uint32_t kWarpVendor = 0x1414; // Microsoft
constexpr uint32_t kWarpDevice = 0x008C; // Basic Render Driver
constexpr uint32_t kMesaVendor = 0x10005;
constexpr uint32_t kLavapipeDevice = 0;

AdapterChoice Pick(const std::span<const AdapterCandidate> adapters, const AdapterChoice::Kind kind, auto&& is_kind) {
	const auto found = std::ranges::find_if(adapters, is_kind);
	if (found == adapters.end()) {
		return {};
	}
	return {.kind = kind, .index = static_cast<std::size_t>(std::distance(adapters.begin(), found))};
}

} // namespace

bool IsOfferedSoftwareAdapter(const AdapterCandidate& adapter) {
	const bool warp =
		adapter.backend == GpuBackend::D3D12 && adapter.vendor_id == kWarpVendor && adapter.device_id == kWarpDevice;
	const bool lavapipe = adapter.backend == GpuBackend::Vulkan
						  && adapter.vendor_id == kMesaVendor
						  && adapter.device_id == kLavapipeDevice;
	return warp || lavapipe;
}

AdapterChoice ChooseAdapter(const std::span<const AdapterCandidate> adapters) {
	const AdapterChoice hardware = Pick(adapters, AdapterChoice::Kind::Hardware, [](const AdapterCandidate& adapter) {
		return !adapter.cpu && !IsOfferedSoftwareAdapter(adapter);
	});
	if (hardware.kind != AdapterChoice::Kind::None) {
		return hardware;
	}
	return Pick(adapters, AdapterChoice::Kind::Software, IsOfferedSoftwareAdapter);
}

} // namespace engine::gfx
