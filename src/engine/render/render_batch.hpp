#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"

// The opaque batch's CPU half: which of the Renderer's draw commands share one GPU-instanced draw. The instanced draw
// itself stays in the Renderer.
namespace engine::render {

// How one draw looks, as the RaylibRenderer's shaders take it.
struct DrawMaterial {
	int texture{-1}; // the Renderer's albedo texture handle (-1 = no texture / solid color)
	core::Rgba tint{.r = 255, .g = 255, .b = 255, .a = 255};
	bool wireframe{false};
	bool cast_shadow{true};
	bool unlit{false};        // draw the tint as-is, skipping the scene lighting
	float alpha_cutoff{0.0F}; // above 0: drop texels whose texture alpha is below it (render::Material::alpha_cutoff)
	bool double_sided{false}; // no back-face culling; the lit shaders flip a back face's normal
	// When false, the draw tests depth but doesn't write it (the translucent pass). The batch ignores it.
	bool depth_write{true};
};

// One draw for the batch. Set exactly one of `mesh` (a built-in unit primitive) and `model` (a loaded model); a model
// command draws sub-mesh `part` with its authored texture, color and double-sided flag. The tint is applied per
// instance, so instances of one mesh and texture batch together whatever their color.
struct RenderCommand {
	int mesh{-1};
	int model{-1};
	int part{0};
	glm::mat4 transform{1.0f};
	DrawMaterial material{};
};

// A contiguous run of `order` indices (see GroupRenderCommands) that share one batch key.
struct RenderBatchGroup {
	uint32_t begin{0};
	uint32_t count{0};
};

// Sorts `order` (indices into `commands`) so that commands sharing the batch key
// (mesh, model, part, texture, wireframe, cast_shadow, unlit, alpha_cutoff, double_sided) are contiguous, and returns
// the resulting group ranges over `order`. The material tint is deliberately NOT part of the key: it is applied
// per-instance, so differently-colored copies of the same mesh/texture still batch into a single instanced draw.
// `order` is resized to match `commands`.
std::vector<RenderBatchGroup>
GroupRenderCommands(std::span<const RenderCommand> commands, std::vector<uint32_t>& order);

// True when a group with `material` may draw as one GPU-instanced call. Instancing covers filled faces only:
// wireframe rasterization needs the per-item draw, which sets that state per mesh.
constexpr bool IsInstanceable(const DrawMaterial& material) { return !material.wireframe; }

} // namespace engine::render
