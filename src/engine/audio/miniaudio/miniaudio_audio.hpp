#pragma once

#include <memory>
#include <span>
#include <string_view>

#include "engine/audio/audio_backend.hpp"

struct ma_sound; // miniaudio's

namespace engine::audio {

// Audio on miniaudio, for desktop and the web: it decodes WAV and Ogg Vorbis, streams music on a thread of its own
// (on the web, from the audio callback) and mixes in stereo at kSynthSampleRate. miniaudio's headers stay in the
// matching .cpp.
class MiniaudioAudio final : public IAudioBackend {
public:
	enum class Output {
		Device,  // the default audio device, opened now and closed with the backend
		Offline, // no device: the mix is pulled with Read(), so a test hears exactly what a player would
	};

	// When no device opens, the failure is logged, every load returns -1 and StartSynth does nothing.
	explicit MiniaudioAudio(Output output = Output::Device);
	~MiniaudioAudio() override;

	int LoadSound(std::string_view path) override;
	void UnloadSound(int handle) override;
	void PlaySound(int handle) override;
	void SetSoundPitch(int handle, float pitch) override;
	void SetSoundVolume(int handle, float volume) override;

	int LoadMusic(std::string_view path) override;
	void UnloadMusic(int handle) override;
	void PlayMusic(int handle, bool loop) override;
	void StopMusic(int handle) override;
	void SetMusicVolume(int handle, float volume) override;

	void StartSynth(ISynthSource& source) override;
	void StopSynth() override;

	// Offline only: renders the next `frames.size() / 2` frames of the mix, interleaved left, right.
	void Read(std::span<float> frames);

private:
	struct Impl;
	// The loaded sound or track of `handle`; null when there is none, or no device.
	[[nodiscard]] ma_sound* Sound(int handle) const;
	[[nodiscard]] ma_sound* Track(int handle) const;

	std::unique_ptr<Impl> impl_; // null when no device opened
};

} // namespace engine::audio
