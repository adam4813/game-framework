#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace engine::gfx {

// The graphics API an adapter runs on. gfx's device start-up maps WebGPU's backend type onto it, so this CPU-only half
// never names WebGPU's types and builds without WebGPU.
enum class GpuBackend { D3D12, Vulkan, Metal, Other };

// The IDs the offered software adapters report: what tells them apart, never the adapter type alone. lavapipe's vendor
// is Mesa's Vulkan vendor ID and its device ID 0.
inline constexpr uint32_t kWarpVendor = 0x1414; // Microsoft
inline constexpr uint32_t kWarpDevice = 0x008C; // Basic Render Driver
inline constexpr uint32_t kMesaVendor = 0x10005;
inline constexpr uint32_t kLavapipeDevice = 0;

// An adapter Dawn offered, as the adapter reports itself.
struct AdapterCandidate {
	GpuBackend backend{GpuBackend::Other};
	bool cpu{false}; // the adapter says it runs on the CPU (WebGPU's adapter type)
	uint32_t vendor_id{0};
	uint32_t device_id{0};
	std::string name; // for the log, the message box and the debug panel's GPU line
};

// Which adapter to start on, and whether the player must be asked first.
struct AdapterChoice {
	enum class Kind {
		Hardware, // a GPU: start on it
		Software, // WARP or lavapipe only: slow, so the player is asked first
		None,     // nothing the game can run on
	};
	Kind kind{Kind::None};
	std::size_t index{0}; // into the list; meaningless for None
};

// Whether `adapter` is a software adapter the game offers to run on: WARP on Direct3D 12 or lavapipe on Vulkan, told
// by backend and vendor and device ID, whatever its adapter type says.
[[nodiscard]] bool IsOfferedSoftwareAdapter(const AdapterCandidate& adapter);

// Picks from `adapters`, listed in order of preference: the first hardware GPU (an adapter neither on the CPU nor a
// known software one), else the first offered software adapter, else none. Other CPU adapters (SwiftShader, llvmpipe
// on OpenGL) are never picked.
[[nodiscard]] AdapterChoice ChooseAdapter(std::span<const AdapterCandidate> adapters);

} // namespace engine::gfx
