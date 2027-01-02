#pragma once

#include <functional>
#include <vector>

#include <flecs.h>

namespace engine::core {

// What a module does when the program is asked to stop, around the game's save, and before the world goes. Each gets
// the real world, between Frames, and any may be left empty.
struct StopStep {
	// Runs before the save, and leaves the world whole.
	std::function<void(flecs::world& world)> beforeSave;
	// Asked again and again after the save, until it answers true or the time for all steps together runs out.
	std::function<bool(flecs::world& world)> finished;
	// Runs as an EngineContext is destroyed, stopped or not, while every type is still registered: Flecs deletes types
	// and entities in no useful order, so what a game's observers read must be removed before that.
	std::function<void(flecs::world& world)> beforeTeardown;
};

// Singleton, registered by the core module. StopProgram (engine/app/stop.hpp) runs the steps in the order added.
struct StopSteps {
	std::vector<StopStep> steps;
};

} // namespace engine::core
