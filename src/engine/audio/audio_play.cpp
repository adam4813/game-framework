#include "audio_play.hpp"

#include "audio_backend.hpp"
#include "audio_components.hpp"
#include "engine/assets/assets.hpp"
#include "engine/ecs/ecs.hpp"

namespace engine::audio {

namespace {

IAudioBackend& Backend(const flecs::world& world) { return *world.get<AudioBackendSingleton>().backend; }

// The handle `Handle` on the Asset `user`'s `Role` pair names, loading the Asset's file through `load` and storing
// the handle the first time. A load the backend reports as failed (-1) is logged once; RaylibAudio hands back
// a handle for a missing file and logs the failure itself. Inside a system `set` is deferred, so a second
// user of the same Asset in that frame calls `load` again: the backend returns the handle it already holds for a
// path, so that costs a lookup, not a second load.
template<typename Role, typename Handle, typename Load>
int HandleOf(const flecs::entity user, Load load) {
	const flecs::entity asset = user.target<Role>();
	if (!asset.is_valid()) {
		return -1;
	}
	if (const auto* loaded = asset.try_get<Handle>()) {
		return loaded->handle;
	}
	const auto* path = asset.try_get<assets::AssetPath>();
	if (path == nullptr) {
		return -1;
	}
	const flecs::world world = asset.world();
	const int handle = load(Backend(world), path->path);
	if (handle < 0) {
		ecs::Log(world).warn("[AudioModule] Failed to load '{}'", path->path);
	}
	asset.set<Handle>({handle});
	return handle;
}

} // namespace

int SoundHandleOf(const flecs::entity user) {
	return HandleOf<UseSound, SoundHandle>(user, [](IAudioBackend& backend, const std::string& path) {
		return backend.LoadSound(path);
	});
}

int MusicHandleOf(const flecs::entity user) {
	return HandleOf<UseMusic, MusicHandle>(user, [](IAudioBackend& backend, const std::string& path) {
		return backend.LoadMusic(path);
	});
}

bool PlaySound(const flecs::world& world, const int handle, const PlayOptions& options) {
	if (handle < 0) {
		return false;
	}
	auto& state = world.get_mut<AudioPlayState>();
	const double now = static_cast<double>(world.get_info()->world_time_total);
	if (options.min_gap > 0.0F) {
		if (const auto it = state.last_played.find(handle);
			it != state.last_played.end() && now - it->second < static_cast<double>(options.min_gap)) {
			return false;
		}
		state.last_played[handle] = now;
	}
	auto& backend = Backend(world);
	const float jitter =
		options.pitch_spread > 0.0F ? 1.0F + options.pitch_spread * (state.pitch_rng.NextFloat() * 2.0F - 1.0F) : 1.0F;
	backend.SetSoundPitch(handle, options.pitch * jitter);
	backend.SetSoundVolume(handle, options.volume * world.get<AudioMix>().effects_gain);
	backend.PlaySound(handle);
	return true;
}

void StartSynth(const flecs::world& world, SynthSource& source) { Backend(world).StartSynth(source); }

void StopSynth(const flecs::world& world) { Backend(world).StopSynth(); }

void SeedPitchJitter(const flecs::world& world, const std::uint64_t seed) {
	world.get_mut<AudioPlayState>().pitch_rng.seed = seed;
}

int FindSound(const flecs::world& world, const std::string_view name) {
	const auto& named = world.get<AudioPlayState>().named_sounds;
	const auto it = named.find(std::string{name});
	if (it == named.end() || !world.is_alive(it->second)) {
		return -1;
	}
	return SoundHandleOf(world.entity(it->second));
}

} // namespace engine::audio
