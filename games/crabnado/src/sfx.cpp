#include "sfx.hpp"

#include <string>

#include "engine/engine.hpp"

using namespace engine;

namespace crabnado {

namespace {

constexpr std::array<const char*, static_cast<size_t>(Sfx::Count)> kFiles{
	"claw_click.wav", "claw_snap.wav", "bubble_pop.wav", "crest.wav", "molt.wav", "boss_slam.wav", "rogue_warning.wav",
	"enemy_defeat.wav", "rock_crush.wav", "player_death.wav", "victory.wav", "stage_sting.wav", "challenge_cleared.wav",
	"storm_warning.wav", "split.wav",
};

// Defeats come in crowds, so they get a minimum gap between plays (seconds).
constexpr float MinGap(const Sfx sfx) {
	switch (sfx) {
	case Sfx::ClawSnap: return 0.08F;
	case Sfx::EnemyDefeat: return 0.06F;
	case Sfx::RockCrush: return 0.1F;
	default: return 0.0F;
	}
}

// How far a sound's pitch may stray from 1 either way, so the repeated ones don't sound identical.
constexpr float PitchSpread(const Sfx sfx) {
	switch (sfx) {
	case Sfx::ClawSnap: return 0.1F;
	case Sfx::BubblePop: return 0.12F;
	case Sfx::EnemyDefeat: return 0.1F;
	case Sfx::RockCrush: return 0.08F;
	default: return 0.0F;
	}
}

} // namespace

void LoadSfx(const flecs::world& world) {
	SfxBank bank;
	for (size_t i = 0; i < kFiles.size(); ++i) {
		// Never destroyed: its pair keeps the sound, and so the handle, for the app's lifetime.
		const flecs::entity holder = world.entity().add<audio::UseSound>(
			assets::LoadSound(world, assets::ResolveAsset(world, std::string{"audio/crabnado/"} + kFiles[i]))
		);
		bank.handles[i] = audio::SoundHandleOf(holder);
	}
	world.component<SfxBank>();
	world.set<SfxBank>(bank);
	ui::SetDefaultClickSound(world, assets::ResolveAsset(world, "audio/crabnado/claw_click.wav"));
}

std::optional<Sfx> FindSfx(const std::string_view name) {
	for (size_t i = 0; i < kFiles.size(); ++i) {
		if (std::string_view{kFiles[i]}.substr(0, std::string_view{kFiles[i]}.rfind('.')) == name) {
			return static_cast<Sfx>(i);
		}
	}
	return std::nullopt;
}

void PlaySfx(const flecs::world& world, const Sfx sfx) {
	audio::PlaySound(
		world,
		world.get<SfxBank>().handles[static_cast<size_t>(sfx)],
		{.min_gap = MinGap(sfx), .pitch_spread = PitchSpread(sfx)}
	);
}

} // namespace crabnado
