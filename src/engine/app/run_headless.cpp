#include "run_headless.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <thread>
#include <utility>

#include "engine/app/app.hpp"
#include "engine/app/flecs_remote.hpp"
#include "engine/app/logging.hpp"
#include "engine/engine_context.hpp"
#include "engine/profiling/profiling_trace.hpp"
#include "engine/save/file/file_save_store.hpp"
#include "engine/save/save.hpp"

#include <spdlog/spdlog.h>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace engine {

namespace {

using Clock = std::chrono::steady_clock;

// Sleeps until `deadline`. Windows' ordinary sleep rounds up to its 15.6 ms timer tick, which would cap the Frame rate
// near 64, so it takes a high-resolution timer there.
void SleepUntil(const Clock::time_point deadline) {
#if defined(_WIN32)
	static const HANDLE timer =
		CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
	const auto left = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - Clock::now()).count();
	LARGE_INTEGER due{};
	due.QuadPart = -(left / 100); // relative, in 100 ns units
	if (left > 0 && timer != nullptr && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE) != 0) {
		WaitForSingleObject(timer, INFINITE);
		return;
	}
#endif
	std::this_thread::sleep_until(deadline);
}

// The null Window on a real clock: a Frame's dt is the time since the last one, and Present waits for the next Frame's
// turn. A Frame that runs late moves the schedule rather than being made up by a run of short ones.
class PacedWindow final : public window::IWindow {
public:
	PacedWindow(std::string asset_root, const double frame_rate) :
			IWindow(std::move(asset_root)),
			period_(std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(1.0 / frame_rate))) {}

	[[nodiscard]] window::WindowPoll
	Poll(const input::CursorLock& cursor_lock, debug::IDebugUiBackend& debug_ui) override {
		window::WindowPoll poll = IWindow::Poll(cursor_lock, debug_ui);
		const auto now = Clock::now();
		// The first Frame has no last one to measure from, so it takes a whole period.
		const std::chrono::duration<double> dt = last_ == Clock::time_point{} ? period_ : now - last_;
		last_ = now;
		time_ += dt.count();
		poll.clock = {
			.dt = static_cast<float>(dt.count()),
			.time = time_,
			.fps = static_cast<int>(std::lround(1.0 / dt.count())),
		};
		return poll;
	}

	void Present() override {
		next_ = std::max(next_ + period_, Clock::now());
		SleepUntil(next_);
	}

private:
	Clock::duration period_;
	Clock::time_point last_;
	Clock::time_point next_{Clock::now()};
	double time_{0.0};
};

} // namespace

int RunHeadless(const HeadlessConfig& config, const std::function<void(flecs::world&)>& setup) {
	InstallLogging(config.log_file);
	// A server's log is read while it runs, often through a pipe.
	spdlog::default_logger()->flush_on(spdlog::level::info);
	const StopSignals stop; // before the world, so it still stands during the teardown

	// The desktop game's layout: assets/ and saves/ beside the executable.
	const auto assets = save::DefaultSaveDirectory().parent_path() / "assets";
	EngineContext context(std::make_unique<PacedWindow>(assets.string(), config.frame_rate));
	auto& world = *context.GetWorld();

	// Before the game's setup imports the save module, so the module keeps this backend.
	save::SetBackend(world, std::make_unique<save::FileSaveStore>(save::DefaultSaveDirectory()));

	if (config.rest_port) {
		InitializeRemoteAPI(world, *config.rest_port);
	}
	if (config.worker_threads > 0) {
		world.set_threads(config.worker_threads);
	}

	const App app(&context);
	setup(world);

	while (!app.QuitRequested() && !stop.Requested()) {
		app.Tick();
		app.PostTick();
		profiling::MarkFrame();
	}
	StopProgram(world, config.save);
	return 0;
}

} // namespace engine
