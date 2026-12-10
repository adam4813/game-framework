#pragma once

#include "engine/platform/platform.hpp"

namespace engine::platform {

// Audio on raylib. Raylib headers are included only in the matching .cpp so raylib types never leak into the rest of the
// codebase.
class RaylibBackend final : public Platform {
public:
	RaylibBackend();
	~RaylibBackend() override;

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

	void StartSynth(audio::SynthSource* source) override;
	void StopSynth() override;
};

} // namespace engine::platform
