#pragma once

#include <expected>
#include <functional>
#include <string>
#include <string_view>

#include <webgpu/webgpu_cpp.h>

namespace engine::gfx {

// The GPU the WebGPU build draws with. The handles are webgpu_cpp.h's, which count references, so a copy shares them
// and the device lives until the last copy goes.
struct Gpu {
	wgpu::Instance instance;
	wgpu::Adapter adapter; // null on the web, where the page keeps it
	wgpu::Device device;
	wgpu::Queue queue;
	// Whether the instance's WaitAny takes a timeout (the TimedWaitAny instance feature): on desktop Dawn, never on the
	// web, where nothing may block a Frame.
	bool timed_wait{false};
	// The adapter's name, for the debug panel's GPU line: Dawn's device name on desktop, the browser's vendor and
	// architecture on the web (empty when it gives none).
	std::string adapter_name;
	// Whether the game runs on a software adapter (WARP or lavapipe), which the player chose to run anyway.
	bool software{false};
};

// How StartGpu picks the desktop adapter. The web ignores it: the page picked the adapter before main ran.
struct GpuStartOptions {
	// False leaves hardware GPUs out, as on a PC without one: how the software path is tried (ENGINE_NO_HARDWARE_GPU).
	bool hardware{true};
	// Asked, with the reason, when only a software adapter was found: true runs on it. Unset runs on it without asking,
	// for a run nobody watches (CI).
	std::function<bool(std::string_view reason)> run_on_software;
};

// Why StartGpu gave no GPU.
struct GpuStartError {
	enum class Kind {
		NoAdapter, // no adapter the game can run on, software included
		Declined,  // only a software adapter, and the player chose not to run on it
		NoDevice,  // an adapter, but no device on it (or, on the web, none from the page)
	};
	Kind kind{Kind::NoAdapter};
	std::string reason;
};

// Starts the GPU. On desktop: Dawn's high-performance adapter if it is a hardware GPU, else its fallback adapter if that
// is WARP or lavapipe (ChooseAdapter) and `options.run_on_software` agrees, logging one warning naming it; then a device
// on it. On the web: the device the page asked for before main ran (tools/wasm_webgpu.js). Asks for `timestamp-query`
// where the adapter has it (unrounded on desktop), and no other optional feature: code that wants one asks the device,
// never assumes it. Validation errors and a lost device are logged. Shows nothing itself: the caller tells the player.
[[nodiscard]] std::expected<Gpu, GpuStartError> StartGpu(const GpuStartOptions& options = {});

#if !defined(__EMSCRIPTEN__)
// Dawn's software adapter on this platform, waiting for it: WARP on Windows, asked for on Direct3D 12 by the LUID DXGI
// gives it (Dawn's fallback request finds none there); elsewhere Vulkan's fallback adapter, which is lavapipe where it is
// the CPU driver installed. Null when there is none, with the reason in `error`. The caller checks what it got
// (ChooseAdapter): Dawn names adapters, not this function.
[[nodiscard]] wgpu::Adapter RequestSoftwareAdapter(const wgpu::Instance& instance, std::string& error);
#endif

} // namespace engine::gfx
