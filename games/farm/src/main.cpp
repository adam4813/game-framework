#include "constants.hpp"
#include "engine/app/run_app.hpp"
#include "farm_game_module.hpp"

int main() {
	return engine::RunApp(
		{.window_title = std::string(app::constants::kWindowTitle),
	     .window_width = app::constants::kWindowWidth,
	     .window_height = app::constants::kWindowHeight,
	     .log_file = "farm.log"},
		[](flecs::world& world) { world.import<farm::FarmGameModule>(); }
	);
}
