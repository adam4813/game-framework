#include "stop.hpp"

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include <spdlog/spdlog.h>

#include "engine/core/stop_steps.hpp"
#include "engine/ecs/ecs.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif !defined(__EMSCRIPTEN__)
#include <csignal>

#include <unistd.h>
#endif

namespace engine {

namespace {

// How long a stop waits, after the save, for the StopSteps to finish.
constexpr std::chrono::seconds kStopWait{2};

// Written from a signal handler (POSIX) or the console's own thread (Windows), so lock-free and nothing else.
std::atomic<bool> g_stop_requested{false};
static_assert(std::atomic<bool>::is_always_lock_free);

#if defined(_WIN32)

// The exit code of a program stopped by a second request.
constexpr UINT kForcedExitCode = 130;

// Set once the console is closing, when the handler never returns.
std::atomic<bool> g_console_closing{false};

// Runs on a thread Windows starts for the event.
BOOL WINAPI OnConsoleEvent(const DWORD event) {
	if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT && event != CTRL_CLOSE_EVENT) {
		return FALSE;
	}
	if (g_stop_requested.exchange(true)) {
		TerminateProcess(GetCurrentProcess(), kForcedExitCode);
	}
	if (event == CTRL_CLOSE_EVENT) {
		// Windows ends the process as soon as this returns. Stay, so the main loop can save and exit by itself, which
		// ends this thread too; Windows still ends a process that takes more than about 5 s.
		g_console_closing = true;
		Sleep(INFINITE);
	}
	return TRUE;
}

#elif !defined(__EMSCRIPTEN__)

struct sigaction g_previous_interrupt;
struct sigaction g_previous_terminate;

void OnStopSignal(const int signal) {
	if (g_stop_requested.exchange(true)) {
		_exit(128 + signal);
	}
}

#endif

} // namespace

StopSignals::StopSignals() {
	g_stop_requested = false;
#if defined(_WIN32)
	SetConsoleCtrlHandler(OnConsoleEvent, TRUE);
#elif !defined(__EMSCRIPTEN__)
	struct sigaction action{};
	action.sa_handler = OnStopSignal;
	sigemptyset(&action.sa_mask);
	action.sa_flags = SA_RESTART;
	sigaction(SIGINT, &action, &g_previous_interrupt);
	sigaction(SIGTERM, &action, &g_previous_terminate);
	// `server | tee log`: Ctrl+C ends tee too, and the next log line must not kill this process before its save. Never
	// restored, since the teardown logs as well.
	signal(SIGPIPE, SIG_IGN);
#endif
}

StopSignals::~StopSignals() {
#if defined(_WIN32)
	// Removing a handler waits for the ones running, so a console close would hang the teardown until Windows killed it.
	if (!g_console_closing) {
		SetConsoleCtrlHandler(OnConsoleEvent, FALSE);
	}
#elif !defined(__EMSCRIPTEN__)
	sigaction(SIGINT, &g_previous_interrupt, nullptr);
	sigaction(SIGTERM, &g_previous_terminate, nullptr);
#endif
}

bool StopSignals::Requested() const { return g_stop_requested; }

void StopProgram(flecs::world& world, const SaveFunction& save) {
	ecs::Log(world).info("[App] Stopping");
	// The log so far reaches the file even if the save hangs and a second Ctrl+C ends the process.
	spdlog::default_logger()->flush();
	// Copied, so a step may add another or change the world's singletons.
	std::vector<core::StopStep> steps;
	if (ecs::HasSingleton<core::StopSteps>(world)) {
		steps = world.get<core::StopSteps>().steps;
	}
	for (const core::StopStep& step : steps) {
		if (step.beforeSave) {
			step.beforeSave(world);
		}
	}
	if (save) {
		save(world);
	}
	const auto deadline = std::chrono::steady_clock::now() + kStopWait;
	// Every step is asked each time, since one may be what another waits for.
	for (;;) {
		bool finished = true;
		for (const core::StopStep& step : steps) {
			if (step.finished && !step.finished(world)) {
				finished = false;
			}
		}
		if (finished || std::chrono::steady_clock::now() >= deadline) {
			return;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds{5});
	}
}

} // namespace engine
