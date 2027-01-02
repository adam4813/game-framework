// Link check for the engine's WASM build: CI's engine workflow builds this instead of every Game Target.
// It is never run. It boots the engine as a game's main.cpp does, with no scenes, so the link exercises the real entry
// point; the whole engine_lib and engine_presentation archives are linked too (see CMakeLists.txt).

#include "engine/app/run_app.hpp"

int main() {
	return engine::RunApp(
		{.window_title = "engine_wasm_link", .window_width = 640, .window_height = 360, .log_file = "wasm_link.log"},
		[](flecs::world&) {}
	);
}
