#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "gpu.hpp"

namespace engine::gfx {

// GPU time per pass, read back without ever waiting on the GPU. Each pass the Renderer times writes a timestamp as it
// begins and ends (`timestampWrites`); the Frame resolves them into one of 3 readback buffers, and its times come back
// up to 3 Frames later. When all 3 are still on their way, that Frame goes untimed rather than wait.
//
// A Frame:
//   timer.BeginFrame();
//   pass_descriptor.timestampWrites = timer.TimePass("opaque"); // per pass; null when not timing
//   ...
//   timer.Resolve(encoder);  // after the last pass, before Finish
//   queue.Submit(...);
//   timer.Submitted();
//   for (const auto& time : timer.TakeLatest()) { ... } // any time; e.g. at the start of the next Frame
//
// Without the device feature `timestamp-query` every call does nothing and TimePass returns null. Map callbacks run
// in Instance::ProcessEvents, which the Renderer calls each Frame.
class GpuTimer {
public:
	static constexpr uint32_t kMaxPasses = 16;   // passes and groups timed per Frame; more go untimed
	static constexpr size_t kFramesInFlight = 3; // readback buffers

	// The GPU time of one pass, or of a group from its first pass's begin to its last one's end, in a Frame.
	struct PassTime {
		std::string_view pass;
		double ms{0.0};
	};

	explicit GpuTimer(const Gpu& gpu);
	GpuTimer(const GpuTimer&) = delete;
	GpuTimer& operator=(const GpuTimer&) = delete;
	GpuTimer(GpuTimer&&) = delete;
	GpuTimer& operator=(GpuTimer&&) = delete;
	~GpuTimer() = default;

	// True when the device has `timestamp-query`.
	[[nodiscard]] bool Supported() const { return static_cast<bool>(querySet_); }
	// True when the times are rounded: a browser rounds timestamps to 100 us. Dawn on desktop asks for unrounded ones
	// (StartGpu). No API reports the rounding, so it follows the platform.
	[[nodiscard]] static constexpr bool Coarse() {
#if defined(__EMSCRIPTEN__)
		return true;
#else
		return false;
#endif
	}

	// Starts timing a Frame, in the first free readback buffer; with none free, the Frame goes untimed.
	void BeginFrame();
	// The timestampWrites for a pass named `pass` (static storage: a string literal), valid until the next call; null
	// when this Frame isn't timed or already has kMaxPasses, which is logged once. A group of `count` passes that run
	// one after another is timed as one: call this for each with its `index`, and time nothing else in between. Null
	// for the passes between its first and last.
	[[nodiscard]] const wgpu::PassTimestampWrites*
	TimePass(std::string_view pass, uint32_t index = 0, uint32_t count = 1);
	// Copies the Frame's timestamps into its readback buffer. Call after the last timed pass ends.
	void Resolve(const wgpu::CommandEncoder& encoder);
	// Starts reading the Frame back. Call after the queue took the Frame's commands.
	void Submitted();
	// The pass times of the newest Frame read back since the last call, in the order its passes ran; empty when none
	// came back. Older Frames that came back at the same time are dropped. Valid until the next call.
	[[nodiscard]] std::span<const PassTime> TakeLatest();

private:
	// A readback buffer and the Frame it holds. Shared with its map callback, which may run after the timer is gone.
	struct Readback {
		enum class State { Free, Mapping, Mapped };
		wgpu::Buffer buffer;
		std::array<std::string_view, kMaxPasses> passes{};
		uint32_t count{0};
		uint64_t frame{0}; // which Frame, counting from 1: the newest wins in TakeLatest
		State state{State::Free};
	};

	wgpu::QuerySet querySet_; // two timestamps per pass or group; null without timestamp-query
	wgpu::Buffer resolve_;    // where the Frame's timestamps resolve, before the copy to its readback buffer
	std::array<std::shared_ptr<Readback>, kFramesInFlight> ring_;
	wgpu::PassTimestampWrites writes_{};
	Readback* current_{nullptr}; // the Frame being recorded, or null when it isn't timed
	bool groupTimed_{false};     // whether the group being recorded got its begin
	bool overflowLogged_{false};
	uint64_t frames_{0};
	std::vector<PassTime> latest_;
};

} // namespace engine::gfx
