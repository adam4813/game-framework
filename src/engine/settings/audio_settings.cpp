#include "audio_settings.hpp"

#include "engine/audio/audio.hpp"
#include "settings_api.hpp"

namespace engine::settings {

void RegisterAudioSettings(const flecs::world& world) {
	world.component<audio::AudioMix>(); // the section applies to it, with or without AudioModule imported
	world.component<AudioSettings>()
		.member<float>("music_volume")
		.range(0.0, 1.0)
		.member<float>("effects_volume")
		.range(0.0, 1.0)
		.member<bool>("music_muted")
		.member<bool>("effects_muted");

	RegisterSettings<AudioSettings>(world, "audio", [](const flecs::world& w, const AudioSettings& audio) {
		w.set<audio::AudioMix>({
			.music_gain = audio.music_muted ? 0.0F : audio.music_volume,
			.effects_gain = audio.effects_muted ? 0.0F : audio.effects_volume,
		});
	});
}

} // namespace engine::settings
