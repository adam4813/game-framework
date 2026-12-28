#pragma once

// The GPU the image tests draw on: a software adapter picked by name and checked by vendor and device ID (never by
// adapter type, which drivers report loosely), so a golden is always compared on the adapter it claims.

#include <chrono>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <string_view>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"

namespace render_images {

enum class AdapterKind {
	Warp,        // Windows' software D3D12 adapter
	Lavapipe,    // Mesa's software Vulkan driver (llvmpipe)
	SwiftShader, // Chrome's software WebGPU adapter (--use-webgpu-adapter=swiftshader)
	Gpu,         // this machine's high-performance GPU, unchecked: for measuring tolerances and local runs
};

// The name the command line and the reports use: warp, lavapipe, swiftshader, gpu.
[[nodiscard]] std::string_view AdapterName(AdapterKind kind);
[[nodiscard]] std::optional<AdapterKind> ParseAdapter(std::string_view name);
// The platform's software adapter: WARP on Windows, lavapipe on Linux, SwiftShader on the web. macOS has none, so it's
// the GPU there.
[[nodiscard]] AdapterKind DefaultAdapter();

// What identifies an adapter: the PCI-style vendor and device IDs on native, the browser's vendor and architecture
// strings on the web, which gives no IDs.
struct AdapterIdentity {
	uint32_t vendor_id{0};
	uint32_t device_id{0};
	std::string vendor;
	std::string architecture;
	std::string description; // for messages only
};

// Whether `identity` is the adapter `kind` names. Gpu matches any adapter.
[[nodiscard]] bool IsAdapter(AdapterKind kind, const AdapterIdentity& identity);

// A device on the adapter `kind` names, with its uncaptured errors counted (ErrorCount). Fails with the reason when
// the adapter isn't there or isn't the one asked for.
struct TestGpu {
	engine::gfx::Gpu gpu;
	AdapterKind kind{AdapterKind::Gpu};
	AdapterIdentity identity;
};
[[nodiscard]] std::expected<TestGpu, std::string> StartTestGpu(AdapterKind kind);

// The WebGPU errors (validation, out of memory, internal) the device has raised since it started.
[[nodiscard]] int ErrorCount();

// Runs the instance's callbacks once; on the web it also yields to the browser (Asyncify), whose callbacks only run
// between tasks.
void PumpGpu(const engine::gfx::Gpu& gpu);

// Pumps the GPU until `done` turns true or kGpuTimeout passes; returns `done`. A software adapter on a busy CI runner
// can take seconds over a Frame, so the wait is by time, not by a count of pumps.
inline constexpr std::chrono::seconds kGpuTimeout{120};
bool WaitFor(const engine::gfx::Gpu& gpu, const bool& done);

} // namespace render_images
