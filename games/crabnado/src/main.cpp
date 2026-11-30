#include "crabnado_constants.hpp"
#include "crabnado_module.hpp"
#include "engine/app/run_app.hpp"

int main() {
	return engine::RunApp(
		{.window_title = std::string(crabnado::constants::kWindowTitle),
	     .window_width = crabnado::constants::kWindowWidth,
	     .window_height = crabnado::constants::kWindowHeight,
	     .log_file = "crabnado.log",
	     .rest_port = crabnado::constants::kRestPort},
		[](flecs::world& world) { world.import<crabnado::CrabnadoModule>(); }
	);
}
