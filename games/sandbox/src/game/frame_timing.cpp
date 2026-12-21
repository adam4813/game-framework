#include "frame_timing.hpp"

#include "engine/engine.hpp"

using namespace engine;

namespace game {

namespace {

constexpr float kWindowSeconds = 1.0F;

} // namespace

std::optional<float> FrameTimeWindow::Add(const float deltaTime) {
	seconds += deltaTime;
	++frames;
	if (seconds < kWindowSeconds) return std::nullopt;
	const float ms = seconds * 1000.0F / static_cast<float>(frames);
	seconds = 0.0F;
	frames = 0;
	return ms;
}

void SetUncapped(const flecs::world& world, const bool uncapped) {
	if (uncapped) {
		world.get_mut<window::WindowSettings>().frame_rate.mode = window::FrameRateMode::Uncapped;
	}
	else {
		world.get_mut<window::WindowSettings>().frame_rate = {};
	}
}

} // namespace game
