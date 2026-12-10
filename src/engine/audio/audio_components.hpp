#pragma once

#include <string>

#include "engine/assets/assets.hpp"

// Playable audio components. An entity carries the audio it plays as data: a SoundEffect or Music component, and an
// Asset Role pair naming the sound or music Asset (ADR 0012), so higher layers (UI, scripting, gameplay systems) never
// juggle raw backend handles. The audio module loads each Asset's file and keeps its playback handle on the Asset.
namespace engine::audio {

// Asset Roles: `(UseSound, sound)` names the sound Asset a SoundEffect plays, `(UseMusic, music)` the track a Music
// streams (assets::LoadSound / assets::LoadMusic). Each pair counts as one user of its Asset.
struct UseSound {
	static constexpr auto kLoad = &assets::LoadSound;
};
struct UseMusic {
	static constexpr auto kLoad = &assets::LoadMusic;
};

// On a sound / music Asset: the backend handle the audio module loaded its file as, or -1 when the load failed. Set
// when a pair first targets the Asset (or at its first play); the file is unloaded when the Asset is destroyed.
struct SoundHandle {
	int handle{-1};
};
struct MusicHandle {
	int handle{-1};
};

// One-shot sound effect attached to an entity, playing the sound Asset of its (UseSound, sound) pair. Call Fire() to
// request playback; the audio module's SoundEffectPlayback system plays the sound once and resets `playing` to false,
// so Fire() is a one-shot trigger, not a continuous flag.
struct SoundEffect {
	bool playing{false};
	// Play options (see PlayOptions): the least world time, in seconds, between two plays of this sound, and how far
	// its pitch may stray from 1 either way. 0 means no gap / no jitter.
	float min_gap{0.0F};
	float pitch_spread{0.0F};

	void Fire() { playing = true; }
};

// Streamed music track attached to an entity, streaming the music Asset of its (UseMusic, music) pair. The
// MusicPlayback system starts it once and applies `volume`. `playing` is runtime
// state: it is set once playback has started, and cleared when the pair names another track. Removing the component
// stops the track; the last pair on a track going frees it.
struct Music {
	bool loop{true};
	float volume{1.0F};
	bool playing{false};
};

// Singleton: the master gain of each channel, 0..1, on top of each sound's own level. MusicPlayback plays a track at
// `Music::volume * music_gain` every frame, so a change reaches a playing track at once; audio::PlaySound scales
// each play's volume by `effects_gain`. The settings module writes it from the player's AudioSettings.
struct AudioMix {
	float music_gain{1.0F};
	float effects_gain{1.0F};
};

} // namespace engine::audio
