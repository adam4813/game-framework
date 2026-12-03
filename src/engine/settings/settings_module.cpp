#include "settings_module.hpp"

#include <string>

#include "audio_settings.hpp"
#include "engine/ecs/ecs.hpp"
#include "settings_registry.hpp"

namespace engine::settings {

SettingsModule::SettingsModule(const flecs::world& world) {
	world.component<SettingsRegistry>().member<std::string>("slot");
	world.set<SettingsRegistry>({});

	RegisterAudioSettings(world);

	ecs::Log(world).info("[SettingsModule] Registered the settings registry and the audio section");
}

} // namespace engine::settings
