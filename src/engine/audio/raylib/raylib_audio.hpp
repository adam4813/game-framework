#pragma once

#include <string_view>

#include "engine/audio/audio_backend.hpp"

namespace engine::audio {

// Audio on raylib, for desktop and the web. Opens the audio device when constructed and closes it when destroyed. One per
// process: raylib has one audio device. raylib headers stay in the matching .cpp. LoadSound returns a handle that
// plays nothing, not -1, for a file that fails to load; raylib logs the failure.
class RaylibAudio final : public IAudioBackend {
public:
	RaylibAudio();
	~RaylibAudio() override;

	int LoadSound(std::string_view path) override;
	void UnloadSound(int handle) override;
	void PlaySound(int handle) override;
	void SetSoundPitch(int handle, float pitch) override;
	void SetSoundVolume(int handle, float volume) override;
	int LoadMusic(std::string_view path) override;
	void UnloadMusic(int handle) override;
	void PlayMusic(int handle, bool loop) override;
	void StopMusic(int handle) override;
	void UpdateMusic(int handle) override;
	void SetMusicVolume(int handle, float volume) override;

	void StartSynth(SynthSource& source) override;
	void StopSynth() override;
};

} // namespace engine::audio
