#pragma once

#include <optional>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "physics_types.hpp"

namespace engine::physics {

// Queries against a world's physics bodies (and character inner bodies), as of the last finished Tick: no
// interpolation, though a body teleported since (its Transform set) is queried where it was moved to. Call them from
// any main-thread system or from outside `progress()`, but not from inside `PhysicsStep` (a query made while the world
// steps logs an error and hits nothing) or a `.multi_threaded()` system (see the README, "Threading"). A world without
// physics hits nothing. Every query takes a `RaycastFilter`: its layer mask and ignored entities apply to all of them.

/// The closest hit along `ray` that `filter` allows. A ray starting inside a convex shape hits it at distance 0, with
/// the normal facing back along the ray.
[[nodiscard]] std::optional<RaycastResult>
Raycast(const flecs::world& world, const Ray& ray, const RaycastFilter& filter = {});

/// Every entity hit along `ray` that `filter` allows, one hit (the nearest) per body, sorted by distance.
[[nodiscard]] std::vector<RaycastResult>
RaycastAll(const flecs::world& world, const Ray& ray, const RaycastFilter& filter = {});

// Shape casts sweep a shape from `ray.origin` along `ray.direction` for `ray.max_distance` and report the first body it
// touches, as `Raycast` does for a ray: `distance` is how far the shape's center traveled, `hit_point` the contact
// point, and `normal` the hit surface's normal there, facing the shape. A shape that starts touching a body hits it at
// distance 0 (the normal then points out of the body along the shortest way out). A degenerate ray, or a size <= 0,
// hits nothing.

/// The first body a sphere of `radius` touches along `ray`.
[[nodiscard]] std::optional<RaycastResult>
SphereCast(const flecs::world& world, const Ray& ray, float radius, const RaycastFilter& filter = {});

/// The first body an upright capsule (its axis along world Y) touches along `ray`. `height` is the length of its
/// cylinder part, as `CollisionShape::capsule_height`, so it spans `height + 2 * radius`, centered on the ray.
[[nodiscard]] std::optional<RaycastResult>
CapsuleCast(const flecs::world& world, const Ray& ray, float radius, float height, const RaycastFilter& filter = {});

// Overlap queries return every entity whose body touches a shape placed in the world, once each, sorted by entity id
// (so the order is the same on every run). Touching surfaces count. A size <= 0 overlaps nothing.

/// Every entity a sphere of `radius` at `center` touches.
[[nodiscard]] std::vector<flecs::entity_t>
OverlapSphere(const flecs::world& world, glm::vec3 center, float radius, const RaycastFilter& filter = {});

/// Every entity an upright capsule at `center` touches; `radius` and `height` as for `CapsuleCast`.
[[nodiscard]] std::vector<flecs::entity_t> OverlapCapsule(
	const flecs::world& world,
	glm::vec3 center,
	float radius,
	float height,
	const RaycastFilter& filter = {}
);

/// Every entity a box of `half_extents`, centered at `center` and turned by `rotation`, touches.
[[nodiscard]] std::vector<flecs::entity_t> OverlapBox(
	const flecs::world& world,
	glm::vec3 center,
	glm::vec3 half_extents,
	const glm::quat& rotation = glm::quat{1.0F, 0.0F, 0.0F, 0.0F},
	const RaycastFilter& filter = {}
);

} // namespace engine::physics
