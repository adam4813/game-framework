#include "audio_play.hpp"

#include "audio_components.hpp"
#include "engine/platform/platform.hpp"

namespace engine::audio {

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
	const auto* sfx = world.entity(it->second).try_get<SoundEffect>();
	return sfx != nullptr ? sfx->handle : -1;
}

} // namespace engine::audio
