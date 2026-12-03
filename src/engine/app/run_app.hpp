#pragma once

#include <functional>
#include <optional>
#include <string>

#include <flecs.h>

namespace engine {

/**
 * What differs between Game Targets. Everything else about startup (logging, the Flecs log handler and system
 * zones, the window backend, the Remote API, the main loop, shutdown) is fixed in RunApp.
 */
struct AppConfig {
	std::string window_title = "Game";
	int window_width = 1280;
	int window_height = 720;
	// Name of the log file next to the executable, truncated at startup (for example "game.log").
	std::string log_file = "game.log";
	// REST port the Remote API serves on. Empty uses the engine default (27750). FLECS_REST_PORT overrides either.
	std::optional<int> rest_port;
	// Flecs worker threads on desktop. WASM runs single-threaded whatever this says; 0 keeps the world single-threaded.
	int worker_threads = 4;
};

/**
 * Runs a Game Target from startup to shutdown and returns the process exit code.
 *
 * `setup` runs once after the EngineContext exists and the world's threads are set, before the first frame. Import the
 * game's Flecs module there, and do any other start-of-game work that needs the world (for example activating a scene).
 *
 * On WASM this hands control to the browser's main loop and does not return normally.
 */
int RunApp(const AppConfig& config, const std::function<void(flecs::world&)>& setup);

} // namespace engine
