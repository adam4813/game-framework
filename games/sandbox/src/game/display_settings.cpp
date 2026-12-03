#include "display_settings.hpp"

#include "engine/engine.hpp"

namespace game {

void RegisterDisplaySettings(const flecs::world& world) {
	world.component<DisplaySettings>().member<bool>("fullscreen");
	engine::settings::RegisterSettings<DisplaySettings>(
		world,
		"display",
		[](const flecs::world& w, const DisplaySettings& display) {
			w.get<engine::platform::PlatformRef>().ptr->SetFullscreen(display.fullscreen);
		}
	);
}

} // namespace game
