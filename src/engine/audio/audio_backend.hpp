#pragma once

#include <memory>
#include <string_view>

#include <flecs.h>

#include "synth_source.hpp"

namespace engine::audio {

// What a world's audio plays through. Games never call it: they play with audio::PlaySound, StartSynth and the
// SoundEffect / Music components, and the audio module drives the backend.
//
// Sounds and music are loaded by asset path and named by the int handle the load returns, -1 for a failed one. A
// negative or unloaded handle is ignored by every call. Main thread only, apart from SynthSource::Render.
//
// This base class is the null adapter, which a world has until SetBackend gives it another: every load fails and every
// call is a no-op, so a headless world (a server, a tool, the tests) is silent without any setup. RaylibAudio
// (audio/raylib/) is the real one; RunApp installs it.
class IAudioBackend {
public:
	IAudioBackend() = default;
	IAudioBackend(const IAudioBackend&) = delete;
	IAudioBackend& operator=(const IAudioBackend&) = delete;
	IAudioBackend(IAudioBackend&&) = delete;
	IAudioBackend& operator=(IAudioBackend&&) = delete;
	virtual ~IAudioBackend() = default;

	// ── Sounds (decoded whole) ──
	// Loading a path already loaded returns the handle it has.
	virtual int LoadSound(std::string_view /*path*/) { return -1; }
	virtual void UnloadSound(int /*handle*/) {}
	virtual void PlaySound(int /*handle*/) {}
	// Pitch (and speed) multiplier applied to the sound's next plays; 1 is unchanged.
	virtual void SetSoundPitch(int /*handle*/, float /*pitch*/) {}
	// Volume (0..1) applied to the sound's next plays; 1 is as recorded.
	virtual void SetSoundVolume(int /*handle*/, float /*volume*/) {}

	// ── Music (streamed, one decoded chunk at a time, for long tracks) ──
	// Loading a path already loaded returns the handle it has.
	virtual int LoadMusic(std::string_view /*path*/) { return -1; }
	virtual void UnloadMusic(int /*handle*/) {}
	// Restarts the track from the start; `loop` makes it wrap.
	virtual void PlayMusic(int /*handle*/, bool /*loop*/) {}
	virtual void StopMusic(int /*handle*/) {}
	// Refills the stream's buffers: call it every Frame while the track plays.
	virtual void UpdateMusic(int /*handle*/) {}
	virtual void SetMusicVolume(int /*handle*/, float /*volume*/) {} // 0..1

	// ── Synth ──
	// The single procedural output stream, pulled straight from `source`.Render() on the audio thread. Starting replaces
	// any running source. `source` must outlive the matching StopSynth() (or the backend); once StopSynth
	// returns, Render() is guaranteed not to be running. A no-op when there is no audio device.
	virtual void StartSynth(SynthSource& /*source*/) {}
	virtual void StopSynth() {}
};

// Singleton: the world's audio backend. Never null once the audio module is imported, which every EngineContext does.
struct AudioBackendSingleton {
	std::unique_ptr<IAudioBackend> backend;
};

// Makes `backend` the world's audio, replacing any other. Call it before anything is loaded or started: the handles
// already on sound and music Assets, and a running synth, belong to the old backend. A null `backend` installs the null
// adapter.
void SetBackend(const flecs::world& world, std::unique_ptr<IAudioBackend> backend);

} // namespace engine::audio
