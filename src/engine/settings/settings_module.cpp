#include "settings_module.hpp"

#include <string>

#include "engine/audio/audio.hpp"
#include "engine/ecs/ecs.hpp"
#include "settings_api.hpp"
#include "settings_components.hpp"

namespace engine::settings {

SettingsModule::SettingsModule(const flecs::world& world) {
	world.component<AudioSettings>()
		.member<float>("music_volume")
		.member<float>("sfx_volume")
		.member<bool>("music_muted")
		.member<bool>("sfx_muted");
	world.component<DisplaySettings>().member<bool>("fullscreen");
	world.component<SettingsConfig>().member<std::string>("slot");
	world.component<MusicLevel>().member<float>("volume");
	world.set<AudioSettings>({});
	world.set<DisplaySettings>({});
	world.set<SettingsConfig>({});

	// === SYSTEM: ApplyMusicSettings ===
	// Unscoped and not Pausable, so music follows the setting in every scene, paused or not. PreUpdate puts it ahead
	// of MusicPlayback, so a track never plays a frame at its unscaled volume.
	world.system<audio::Music, const MusicLevel>("ApplyMusicSettings")
		.kind(flecs::PreUpdate)
		.each([](const flecs::iter& it, size_t, audio::Music& music, const MusicLevel& level) {
			music.volume = level.volume * MusicGain(it.world().get<AudioSettings>());
		});

	ecs::Log(world).info("[SettingsModule] Registered audio and display settings");
}

} // namespace engine::settings
