#include "physics_queries.hpp"

#include "jolt/jolt_backend.hpp"

namespace engine::physics {

std::optional<RaycastResult> Raycast(const flecs::world& world, const Ray& ray, const RaycastFilter& filter) {
	const auto* backend = world.try_get<JoltBackend>();
	return backend ? backend->Raycast(ray, filter) : std::nullopt;
}

std::vector<RaycastResult> RaycastAll(const flecs::world& world, const Ray& ray, const RaycastFilter& filter) {
	const auto* backend = world.try_get<JoltBackend>();
	return backend ? backend->RaycastAll(ray, filter) : std::vector<RaycastResult>{};
}

std::optional<RaycastResult>
SphereCast(const flecs::world& world, const Ray& ray, const float radius, const RaycastFilter& filter) {
	const auto* backend = world.try_get<JoltBackend>();
	if (!backend || radius <= 0.0F) return std::nullopt;
	return backend->CastShape({.type = ShapeType::Sphere, .sphere_radius = radius}, ray, filter);
}

std::optional<RaycastResult> CapsuleCast(
	const flecs::world& world,
	const Ray& ray,
	const float radius,
	const float height,
	const RaycastFilter& filter
) {
	const auto* backend = world.try_get<JoltBackend>();
	if (!backend || radius <= 0.0F || height <= 0.0F) return std::nullopt;
	return backend->CastShape(
		{.type = ShapeType::Capsule, .capsule_radius = radius, .capsule_height = height},
		ray,
		filter
	);
}

std::vector<flecs::entity_t>
OverlapSphere(const flecs::world& world, const glm::vec3 center, const float radius, const RaycastFilter& filter) {
	const auto* backend = world.try_get<JoltBackend>();
	if (!backend || radius <= 0.0F) return {};
	return backend->Overlap(
		{.type = ShapeType::Sphere, .sphere_radius = radius},
		center,
		glm::quat{1.0F, 0.0F, 0.0F, 0.0F},
		filter
	);
}

std::vector<flecs::entity_t> OverlapCapsule(
	const flecs::world& world,
	const glm::vec3 center,
	const float radius,
	const float height,
	const RaycastFilter& filter
) {
	const auto* backend = world.try_get<JoltBackend>();
	if (!backend || radius <= 0.0F || height <= 0.0F) return {};
	return backend->Overlap(
		{.type = ShapeType::Capsule, .capsule_radius = radius, .capsule_height = height},
		center,
		glm::quat{1.0F, 0.0F, 0.0F, 0.0F},
		filter
	);
}

std::vector<flecs::entity_t> OverlapBox(
	const flecs::world& world,
	const glm::vec3 center,
	const glm::vec3 half_extents,
	const glm::quat& rotation,
	const RaycastFilter& filter
) {
	const auto* backend = world.try_get<JoltBackend>();
	if (!backend || glm::any(glm::lessThanEqual(half_extents, glm::vec3{0.0F}))) return {};
	return backend->Overlap({.type = ShapeType::Box, .box_half_extents = half_extents}, center, rotation, filter);
}

} // namespace engine::physics
