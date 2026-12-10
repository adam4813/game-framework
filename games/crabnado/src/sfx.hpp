#pragma once

#include <array>
#include <optional>
#include <string_view>

#include <flecs.h>

// Crabnado's sound effects: a bank of sound handles, loaded once and played by name.
namespace crabnado {

enum class Sfx { ClawClick, ClawSnap, BubblePop, Crest, Molt, BossSlam, RogueWarning, EnemyDefeat, RockCrush, PlayerDeath, Victory, StageSting, ChallengeCleared, StormWarning, Split, Count };

// Singleton: the playback handle of each Sfx (-1 when it failed to load or there is no audio device).
struct SfxBank {
	std::array<int, static_cast<size_t>(Sfx::Count)>
		handles{-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1};
};

// Loads every sound into the SfxBank singleton and makes ClawClick the default UI button click. The sounds stay
// loaded for the life of the app.
void LoadSfx(const flecs::world& world);

// The Sfx whose sound file is `name` without its extension ("boss_slam"), or nullopt: how a script's Sting(id) names one.
[[nodiscard]] std::optional<Sfx> FindSfx(std::string_view name);

// Plays `sfx` once. Does nothing if it didn't load, or if a crowded sound (a snap, defeat or crush) played moments ago.
void PlaySfx(const flecs::world& world, Sfx sfx);

} // namespace crabnado
