#include "audio_play.hpp"

#include "audio_components.hpp"
#include "engine/assets/assets.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/platform/platform.hpp"

namespace engine::audio {

namespace {

// The handle `Handle` on the Asset `user`'s `Role` pair names, loading the Asset's file through `load` and storing
// the handle the first time. A load the platform reports as failed (-1) is logged once; raylib's desktop backend
// hands back a handle for a missing file and logs the failure itself. Inside a system `set` is deferred, so a second
// user of the same Asset in that frame calls `load` again: raylib returns the handle it already holds for a path
// (the headless platform loads nothing), so that costs a lookup, not a second load.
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
	const int handle = load(world.get<platform::PlatformRef>().ptr, path->path);
	if (handle < 0) {
		ecs::Log(world).warn("[AudioModule] Failed to load '{}'", path->path);
	}
	asset.set<Handle>({handle});
	return handle;
}

} // namespace

int SoundHandleOf(const flecs::entity user) {
	return HandleOf<UseSound, SoundHandle>(user, [](platform::Platform* platform, const std::string& path) {
		return platform->LoadSound(path);
	});
}

int MusicHandleOf(const flecs::entity user) {
	return HandleOf<UseMusic, MusicHandle>(user, [](platform::Platform* platform, const std::string& path) {
		return platform->LoadMusic(path);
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
	auto* platform = world.get<platform::PlatformRef>().ptr;
	const float pitch =
		options.pitch_spread > 0.0F ? 1.0F + options.pitch_spread * (state.pitch_rng.NextFloat() * 2.0F - 1.0F) : 1.0F;
	platform->SetSoundPitch(handle, pitch);
	platform->SetSoundVolume(handle, world.get<AudioMix>().effects_gain);
	platform->PlaySound(handle);
	return true;
}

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
