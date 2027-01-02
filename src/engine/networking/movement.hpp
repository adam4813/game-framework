#pragma once

// Internal to the networking module: movement, networking's own Latest state, as two parts. The pose is the position as
// three floats and the orientation as a quaternion's smallest three; the scale is a part of its own, so it travels only
// when it changes.

#include <array>

#include <flecs.h>

#include "latest_state.hpp"

namespace engine::networking {

inline constexpr PartId kPosePart = 0;
inline constexpr PartId kScalePart = 1;

// The PartTypes of kPosePart and kScalePart, in that order.
std::array<PartType, 2> MovementPartTypes();

// Appends `entity`'s movement, read from WorldTransform when it has WorldTransformOwned (a physics body moves only
// that), otherwise from Transform. Nothing for an entity with neither, or with NoMovementReplication.
void CaptureMovement(const flecs::world& world, flecs::entity entity, Parts& parts);

// Writes the movement in `changed` to the same place on `entity`, which was chosen by the same rule, through `stage`.
// Parts that aren't movement are skipped.
void WriteMovement(const flecs::world& world, const flecs::world& stage, flecs::entity_t entity, const Parts& changed);

} // namespace engine::networking
