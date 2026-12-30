#pragma once

#include <span>

namespace engine::audio {

// Sample rate of the procedural audio stream (mono f32). Matches most desktop devices and browser
// AudioContexts, so the backend usually skips resampling.
inline constexpr float kSynthSampleRate = 48000.0F;

// Procedural audio generator, rendered by the audio backend on the audio thread (see
// audio::StartSynth). Render() fills `out` (mono, kSynthSampleRate) and may be asked for any
// frame count, including odd ones. The device waits for it: it must never lock, allocate, log, or touch
// the audio backend or Flecs. Read game input through SynthParam / SynthTrigger.
class ISynthSource {
public:
	virtual ~ISynthSource() = default;
	virtual void Render(std::span<float> out) noexcept = 0;
};

} // namespace engine::audio
