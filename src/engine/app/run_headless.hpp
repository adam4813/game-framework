#pragma once

#include <functional>
#include <optional>
#include <string>

#include <flecs.h>

#include "engine/app/stop.hpp"

namespace engine {

// What differs between headless programs (a Dedicated Server, a tool). The rest is fixed in RunHeadless.
struct HeadlessConfig {
	// Name of the log file, truncated at startup.
	std::string log_file = "server.log";
	// Frames per second, above zero. The fixed step's Tick rate is set apart (fixed_step::FixedStepConfig).
	double frame_rate = 60.0;
	// Port the Flecs Remote API serves on. Empty, the default, leaves the API off, whatever FLECS_REST_PORT says: a
	// public server doesn't expose it by accident. When set, FLECS_REST_PORT overrides the number.
	std::optional<int> rest_port;
	// Flecs worker threads; 0 keeps the world single-threaded.
	int worker_threads = 4;
	// Runs once before a clean exit (the game quitting, Ctrl+C, SIGTERM), between Frames, the world still whole.
	SaveFunction save;
};

/**
 * RunApp without a window, GPU or sound device, for a program in `engine_lib` alone. Returns the process exit code.
 *
 * `setup` runs once, as in RunApp. Frames then run at `frame_rate` until the game sets window::QuitRequest or the
 * process is asked to stop (StopSignals); `save` runs and the world is torn down. Saves go to `saves/` and assets load
 * from `assets/`, both beside the executable. Desktop only.
 */
int RunHeadless(const HeadlessConfig& config, const std::function<void(flecs::world&)>& setup);

} // namespace engine
