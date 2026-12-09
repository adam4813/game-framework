#include "settings_module.hpp"

#include <string>

#include "audio_settings.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/save/save.hpp"
#include "settings_registry.hpp"

namespace engine::settings {

SettingsModule::SettingsModule(flecs::world& world) {
	world.import<save::SaveModule>(); // the settings slot is a save slot

	world.component<SettingsRegistry>().member<std::string>("slot");
	world.set<SettingsRegistry>({});

	RegisterAudioSettings(world);

	ecs::Log(world).info("[SettingsModule] Registered the settings registry and the audio section");
}

} // namespace engine::settings
