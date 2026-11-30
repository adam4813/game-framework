#include "engine/app/run_app.hpp"
#include "room/room_constants.hpp"
#include "room/room_scene.hpp"
#include "signal_room_module.hpp"

int main() {
	// Signal Room serves on its own port so it can run beside the sandbox or another game (FLECS_REST_PORT still
	// overrides it). It runs single-threaded, as it always has.
	return engine::RunApp(
		{.window_title = "Signal Room",
	     .window_width = 1280,
	     .window_height = 720,
	     .log_file = "signal_room.log",
	     .rest_port = signal_room::kRestPort,
	     .worker_threads = 0},
		[](flecs::world& world) {
			world.import<signal_room::SignalRoomModule>();
			// No menus until the meta spec: boot straight into the Room.
			signal_room::StartRoom(world, signal_room::kBootShift);
		}
	);
}
