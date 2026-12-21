#pragma once

#include <optional>

#include <flecs.h>

namespace game {

// Averages Frame times over a one-second window, for a scene's frame-time readout (Many Lights, the Cube draw stress).
struct FrameTimeWindow {
	float seconds{0.0F};
	int frames{0};

	// Adds one Frame of `deltaTime` seconds. Returns the window's average in milliseconds when it closes, which starts
	// the next window.
	std::optional<float> Add(float deltaTime);
};

// Paces Frames as fast as the machine allows (true), to measure frame times, or back at the Frame rate's cap (false).
// Only the mode changes, so the cap stays what it was.
void SetFrameRateUncapped(const flecs::world& world, bool uncapped);

} // namespace game
