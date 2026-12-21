#pragma once

#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include <webgpu/webgpu_cpp.h>

namespace engine::gfx {

// Why the GPU device was lost, once it was: the desktop device's lost callback writes it, from whatever thread Dawn
// runs it on, and DeviceLostReason reads it. A device closing (destroyed at shutdown, its callback cancelled) isn't a
// loss and writes nothing.
class DeviceLoss {
public:
	void Report(std::string reason);
	[[nodiscard]] std::optional<std::string> Reason() const;

private:
	mutable std::mutex mutex_;
	std::optional<std::string> reason_;
};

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
	// Shared with the device's lost callback (desktop only: the web asks the page, DeviceLostReason).
	std::shared_ptr<DeviceLoss> loss;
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
// never assumes it. Validation errors are logged; a lost device is told by DeviceLostReason. Shows nothing itself: the
// caller tells the player.
[[nodiscard]] std::expected<Gpu, GpuStartError> StartGpu(const GpuStartOptions& options = {});

// Starts the GPU again after the last one's device was lost, as StartGpu does with `options`, which say whether it may
// be the software adapter: the caller lets it only when the game was already running there (no switch to software
// mid-game). On the web the page asks the browser for the new device (tools/wasm_webgpu.js), which comes back a Frame
// or more later: null until then, so call it again each Frame until it gives a Gpu or an error; the next call after an
// error asks again.
[[nodiscard]] std::expected<std::optional<Gpu>, GpuStartError> RestartGpu(const GpuStartOptions& options);

// Why `gpu`'s device was lost, or null while it works. A device closing at shutdown isn't lost. On the web any loss
// of the page's device counts, `destroy()` included: the engine never destroys it, so that is a test making one.
[[nodiscard]] std::optional<std::string> DeviceLostReason(const Gpu& gpu);

// Loses `gpu`'s device on purpose, as a driver reset would, to try recovery (render::DeviceLossDrill): Dawn's
// ForceLoss on desktop, the device's destroy() on the web. DeviceLostReason says so once the loss lands: at once on
// desktop, a Frame later on the web.
void ForceDeviceLoss(const Gpu& gpu);

#if !defined(__EMSCRIPTEN__)
// Dawn's software adapter on this platform, waiting for it: WARP on Windows, asked for on Direct3D 12 by the LUID DXGI
// gives it (Dawn's fallback request finds none there); elsewhere Vulkan's fallback adapter, which is lavapipe where it is
// the CPU driver installed. The reason when there is none. The caller checks what it got (ChooseAdapter): Dawn names
// adapters, not this function.
[[nodiscard]] std::expected<wgpu::Adapter, std::string> RequestSoftwareAdapter(const wgpu::Instance& instance);
#endif

} // namespace engine::gfx
