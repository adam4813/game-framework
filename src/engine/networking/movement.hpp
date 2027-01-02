#pragma once

// Internal to the networking module: movement, networking's own Latest state, as two parts. The first says where an
// entity is placed and its pose there: which parent it is under, the position as three floats and the orientation as a
// quaternion's smallest three, all relative to that parent, in one blob so that they can't arrive apart. The scale is a
// part of its own, so it travels only when it changes; it goes in the same Message as the rest of its entity.

#include <array>
#include <optional>
#include <string>
#include <unordered_map>

#include <flecs.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "engine/spatial/spatial_components.hpp"
#include "latest_state.hpp"

namespace engine::networking {

inline constexpr PartId kPosePart = 0;
inline constexpr PartId kScalePart = 1;

// Which parent a Client is to have an entity under.
enum class Place : std::uint8_t {
	Home = 0,  // the one it had as the Client came by it: its prefab's or Level's, or none
	Child = 1, // another Replicated Entity
	World = 2, // none: the Server's parent, if it has one, isn't replicated
};

struct Placement {
	Place place{Place::Home};
	NetworkId parent{NetworkId::None}; // for Child

	bool operator==(const Placement&) const = default;
};

// A position and orientation, relative to the parent a Placement names.
struct Pose {
	glm::vec3 position;
	glm::quat orientation;
};

// What an entity's movement parts say.
struct Movement {
	Placement placement;
	std::optional<Pose> pose;
	std::optional<glm::vec3> scale;
	std::uint8_t teleports{0}; // counts MarkTeleport calls, modulo kTeleportCounts
};

inline constexpr std::uint8_t kTeleportCounts = 8;

// On a Server's entity: how often the game has said it teleported.
struct TeleportCount {
	std::uint8_t count{0};
};

// Nothing when `parts` hold no movement.
std::optional<Movement> MovementIn(const Parts& parts);

// `entity`'s transform under its parent, read from its WorldTransform when it has WorldTransformOwned.
std::optional<spatial::Transform> LocalTransform(const flecs::world& world, flecs::entity entity);

// Writes `local`, a transform under `parent`, to `entity`, with a set so that physics takes it.
void WriteLocal(
	const flecs::world& world,
	const flecs::world& stage,
	flecs::entity entity,
	flecs::entity parent,
	const spatial::Transform& local
);

// The PartTypes of kPosePart and kScalePart, in that order.
std::array<PartType, 2> MovementPartTypes();

// Appends `entity`'s movement: its transform under the parent `placement` names, and for World its transform in the
// world. Read from WorldTransform when it has WorldTransformOwned (a physics body moves only that), otherwise from
// Transform. An entity with neither, or with NoMovementReplication, has no pose, and then gets a part only when `moved`
// says it has been placed away from Home.
void CaptureMovement(
	const flecs::world& world,
	flecs::entity entity,
	const Placement& placement,
	bool moved,
	Parts& parts
);

// Where `parts` place an entity. Nothing when they hold no movement.
std::optional<Placement> PlacementIn(const Parts& parts);

// `entity`'s transform in the world as it is now, composed from its parents' rather than read from a WorldTransform
// that propagation may not have reached yet. The identity for a null entity.
glm::mat4 WorldMatrix(const flecs::world& world, flecs::entity entity);

// Writes the movement in `parts` to `entity`, as its transform under the parent it has now in `world`, through `stage`.
// Parts that aren't movement are skipped. A WorldTransformOwned entity has its WorldTransform composed from that.
void WriteMovement(const flecs::world& world, const flecs::world& stage, flecs::entity_t entity, const Parts& parts);

// Sets `entity`'s WorldTransform from its Transform under its parent, where that differs from what it holds.
void ComposeUnderParent(const flecs::world& world, const flecs::world& stage, flecs::entity_t entity);

// The names taken off entities while they are somewhere another has theirs.
using DisplacedNames = std::unordered_map<flecs::entity_t, std::string>;

// Moves `entity` under `parent` (0 for none). Where another entity there has its name, the name is held in `names` until
// it moves on: two of one name would leave neither to be found once the newcomer had gone.
void SetParent(
	const flecs::world& world,
	const flecs::world& stage,
	flecs::entity_t entity,
	flecs::entity_t parent,
	DisplacedNames& names
);

// As SetParent, and writes a transform that leaves the entity where it is in the world.
void ReparentInPlace(
	const flecs::world& world,
	const flecs::world& stage,
	flecs::entity_t entity,
	flecs::entity_t parent,
	DisplacedNames& names
);

} // namespace engine::networking
