#pragma once

#include <functional>

#include <flecs.h>

namespace engine {

// What a program saves before it exits (AppConfig::save, HeadlessConfig::save). It gets the real world, whole and
// between Frames.
using SaveFunction = std::function<void(flecs::world&)>;

// While one lives, Ctrl+C and SIGTERM (on Windows: Ctrl+C, Ctrl+Break and closing the console) only record that the
// program was asked to stop; the main loop reads Requested() between Frames and stops cleanly. A second one ends the
// process at once with a non-zero exit code, for a stop that hangs. Keep one at a time, made before the main loop and
// outliving the teardown. It does nothing on the web.
class StopSignals {
public:
	StopSignals();
	~StopSignals();
	StopSignals(const StopSignals&) = delete;
	StopSignals& operator=(const StopSignals&) = delete;
	StopSignals(StopSignals&&) = delete;
	StopSignals& operator=(StopSignals&&) = delete;

	[[nodiscard]] bool Requested() const;
};

// Everything a clean stop does before the world is torn down, in order: each core::StopStep's beforeSave, the save, then
// a wait of up to 2 seconds for the steps to finish. Call it once, between Frames. A second Ctrl+C or SIGTERM ends the
// process at once, during the wait too.
void StopProgram(flecs::world& world, const SaveFunction& save);

} // namespace engine
