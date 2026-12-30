#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>

#include <flecs.h>

#include "engine/ecs/singletons.hpp"
#include "synth_source.hpp"

namespace engine::audio {

// How one play of a sound behaves. A sound fired many times a frame (impacts, pickups, footsteps) would stack into a
// loud smear, and identical repeats sound mechanical.
struct PlayOptions {
	// Pitch (and speed) multiplier; 1 is as recorded.
	float pitch{1.0F};
	// 0..1, scaled by AudioMix::effects_gain; 1 is as recorded.
	float volume{1.0F};
	// The least world time (seconds) between two plays of the same handle; a play inside the gap is dropped. 0 = none.
	float min_gap{0.0F};
	// The play's pitch is drawn uniformly from pitch * (1 +/- pitch_spread). 0 = no jitter.
	float pitch_spread{0.0F};
};

// Singleton: the state PlaySound keeps between calls. Aggregate, so `set<AudioPlayState>({})` works.
struct AudioPlayState {
	// World time of each handle's last accepted play, for min_gap.
	std::unordered_map<int, double> last_played;
	// The pitch jitter stream. Its own generator, not the world's ecs::RngState, so adding a sound or a jitter never
	// shifts a gameplay roll.
	ecs::RngState pitch_rng{.seed = 0x5EEDA0D10ULL};
	// SoundEffect entities by name, filled by the "sound_effect" level loader, for FindSound.
	std::unordered_map<std::string, flecs::entity_t> named_sounds;
};

// Plays `handle` once under `options`. Returns false when nothing played: a negative handle, or a play inside the
// handle's min_gap.
bool PlaySound(const flecs::world& world, int handle, const PlayOptions& options = {});

// Starts the world's one synth stream, pulled from `source` on the audio thread, replacing any running one. `source`
// must outlive the matching StopSynth: once that returns, Render() is guaranteed not to be running. The EngineContext
// stops the synth before its world goes, so a scene may own the source. Silent when there is no audio device. C++ only:
// a script can't render samples.
void StartSynth(const flecs::world& world, ISynthSource& source);
void StopSynth(const flecs::world& world);

// Reseeds the pitch jitter stream, so a test (or a replay) hears the same pitches every run.
void SeedPitchJitter(const flecs::world& world, std::uint64_t seed);

// The playback handle of the sound / music Asset `user`'s (UseSound, sound) / (UseMusic, music) pair names, inherited
// pairs included, loading the Asset's file the first time. -1 when it names none or the file failed to load.
int SoundHandleOf(flecs::entity user);
int MusicHandleOf(flecs::entity user);

// The handle of the SoundEffect entity registered under `name` (its level JSON "name", else its entity name), or -1
// when none is, or it has no loaded sound.
int FindSound(const flecs::world& world, std::string_view name);

} // namespace engine::audio
