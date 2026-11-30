#pragma once

#include <string>

// Player settings the engine persists for every game: audio volume and mutes, and fullscreen.
namespace engine::settings {

// Singleton: sound levels, 0..1. The effective level of a channel is its volume, or 0 while it is muted. Change it
// through SetAudioSettings, which applies it and saves; a bare `set<AudioSettings>` does neither.
struct AudioSettings {
	float music_volume{0.7F};
	float sfx_volume{0.8F};
	bool music_muted{false};
	bool sfx_muted{false};
};

// Singleton: window settings. Change it through SetDisplaySettings.
struct DisplaySettings {
	bool fullscreen{false};
};

// Singleton: where the settings are saved. `slot` is the save slot name (Platform::WriteSave); a game that wants its
// own slot calls LoadSettings(world, slot).
struct SettingsConfig {
	std::string slot{"settings"};
};

// Beside an audio::Music: the track's own level, 0..1. The ApplyMusicSettings system writes
// Music::volume = volume * the music channel's gain every frame, so a track fades by changing this and the player's
// setting scales it. Music without a MusicLevel keeps whatever volume it sets itself.
struct MusicLevel {
	float volume{1.0F};
};

} // namespace engine::settings
