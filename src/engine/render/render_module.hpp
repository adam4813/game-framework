#pragma once

#include <flecs.h>

namespace engine::render {

/// Rendering module for Flecs ECS integration.
/// Registers primitive render components (cube, sphere, quad, capsule, mesh) and the systems
/// that draw entities carrying those components plus a spatial::WorldTransform through the
/// platform layer's 3D API.
class RenderModule {
public:
	explicit RenderModule(const flecs::world& world);
};

/// The entity whose Material, textures and shader `e` draws with: `e` itself when it has an inline Material, else its
/// RenderWith target, else its parent's RenderWith target (an overflow chunk under its carrier). Invalid when none.
[[nodiscard]] flecs::entity MaterialSourceOf(flecs::entity e);

} // namespace engine::render
