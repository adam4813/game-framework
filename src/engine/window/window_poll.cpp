#include "window_poll.hpp"

#include <utility>

#include <flecs.h>

#include "engine/debug/debug.hpp"
#include "engine/input/input.hpp"
#include "window_backend.hpp"
#include "window_components.hpp"

namespace engine::window {

namespace {

template<typename Event>
void Raise(const flecs::world& world, const Event& event) {
	world.event<Event>().template id<WindowState>().entity(world.entity<WindowState>()).ctx(event).emit();
}

} // namespace

void PollWindow(const flecs::world& world) {
	auto& window = *world.get<WindowRef>().ptr;
	window.ApplySettings(world.get<WindowSettings>());
	WindowPoll poll = window.Poll(world.get<input::CursorLock>(), debug::GetDebugUi(world));

	const WindowState before = std::exchange(world.get_mut<WindowState>(), poll.state);
	const bool was_locked = world.get<input::InputSample>().cursor_locked;
	const bool locked = poll.input.cursor_locked;
	world.get_mut<FrameClock>() = poll.clock;
	world.get_mut<input::InputSample>() = std::move(poll.input);

	// Raised last, so a handler reads this Frame's values.
	if (before.width != poll.state.width || before.height != poll.state.height) {
		Raise(world, WindowResized{.width = poll.state.width, .height = poll.state.height});
	}
	if (before.focused != poll.state.focused) {
		Raise(world, FocusChanged{.focused = poll.state.focused});
	}
	if (was_locked != locked) {
		Raise(world, CursorLockChanged{.locked = locked});
	}
	if (poll.close_requested) {
		world.get_mut<QuitRequest>().wanted = true;
		world.event<CloseRequested>().id<WindowState>().entity(world.entity<WindowState>()).emit();
	}
}

} // namespace engine::window
