#pragma once

#include <expected>
#include <string>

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
};

// Starts the GPU: on desktop, Dawn's high-performance adapter and a device on it; on the web, the device the page asked
// for before main ran (tools/wasm_webgpu.js). Asks for `timestamp-query` where the adapter has it (unrounded on
// desktop), and no other optional feature: code that wants one asks the device, never assumes it. Validation errors and
// a lost device are logged. Fails with the reason when there is no adapter or no device.
[[nodiscard]] std::expected<Gpu, std::string> StartGpu();

} // namespace engine::gfx
