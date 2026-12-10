#pragma once

#include <flecs.h>

namespace engine::input {

/// Input module for Flecs ECS integration
/// Registers input state singleton and input-related systems.
/// The window's poll fills the InputSample singleton each Frame; InputPoll copies it into InputState.
class InputModule {
public:
	/// Initialize input module and register input components/systems with Flecs
	/// A world that runs InputPoll needs the debug module too: InputPoll asks the debug UI what input it captured
	explicit InputModule(const flecs::world& world);
};

} // namespace engine::input
