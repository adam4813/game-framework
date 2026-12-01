#pragma once

#include <flecs.h>

// The settings section every game gets: the player's music and sound-effect levels.
namespace engine::settings {

// Singleton, section "audio": each channel's volume, 0..1, and a mute. It drives audio::AudioMix (a channel's gain is
// its volume, or 0 while muted), so it scales every Music track and every sound played through audio::PlaySound.
// Change it with `world.set<AudioSettings>(v)`, which applies and saves.
struct AudioSettings {
	float music_volume{0.7F};
	float effects_volume{0.8F};
	bool music_muted{false};
	bool effects_muted{false};
};

// Reflects AudioSettings (volumes ranged 0..1) and registers it as the "audio" section. SettingsModule calls it.
void RegisterAudioSettings(const flecs::world& world);

} // namespace engine::settings
