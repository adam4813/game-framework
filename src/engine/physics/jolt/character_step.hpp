#pragma once

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/physics/character_replay.hpp"
#include "engine/physics/physics_components.hpp"
#include "engine/physics/physics_types.hpp"
#include "engine/spatial/spatial.hpp"

namespace engine::physics {

class JoltBackend;

// The pieces `StepCharacterTick` shares with the fixed step's systems, so the two can't drift apart.

/// What a character is asked to do this Tick: its `CharacterMove` (absent: stand still) under its own `Gravity`
/// (absent: `world_gravity`).
[[nodiscard]] CharacterStepInput
MakeCharacterStepInput(const CharacterMove* move, const Gravity* gravity, const glm::vec3& world_gravity);

/// Resets `move->jump_speed` to 0 in place (null: nothing to do): a request lasts one step.
void ConsumeJumpRequest(CharacterMove* move);

/// Writes a stepped character's position to `local` (never its rotation, which the game owns) and its ground state and
/// velocity to `state`, and records the position as written so `CharacterTeleport` doesn't take it for a teleport. In
/// place, without `modified<>`: `TransformPropagation` recomputes `WorldTransform` every Frame.
void WriteCharacterBack(JoltBackend& backend, flecs::entity_t entity, spatial::Transform& local, CharacterState& state);

} // namespace engine::physics
