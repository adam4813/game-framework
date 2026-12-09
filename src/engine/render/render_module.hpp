#pragma once

#include <flecs.h>

namespace engine::render {

/// Rendering module for Flecs ECS integration.
/// Registers the render components (shapes, models, materials, cameras, lights) and the extraction systems that fill
/// the RenderFrame from them each Frame. It draws nothing: the Renderer draws the frame (renderer.hpp, ADR 0010).
class RenderModule {
public:
	explicit RenderModule(const flecs::world& world);
};

/// The entity whose Material, textures and shader `e` draws with: `e` itself when it has an inline Material, else its
/// RenderWith target, else its parent's RenderWith target (an overflow chunk under its carrier). Invalid when none.
[[nodiscard]] flecs::entity MaterialSourceOf(flecs::entity e);

} // namespace engine::render
