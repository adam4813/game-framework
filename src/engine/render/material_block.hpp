#pragma once

#include <array>
#include <cstddef>
#include <span>

#include <glm/vec4.hpp>

#include "engine/gfx/shaders/shader_manifest.hpp"
#include "render_frame.hpp"

namespace engine::render {

// One material's block, laid out as the Material struct the engine generates for its surface shader
// (gfx::MaterialDeclarations): one slot of the material group's storage buffer.
using MaterialBlock = std::array<std::byte, gfx::kMaterialBlockBytes>;

// `material`'s block, its colors (the material's and the color params) linear: its color in 0..1
// (bytes 0-15), its emissive times its strength (16-27), alpha_cutoff (28), metallic (32), roughness (36), normal_scale (40) and
// occlusion_strength (44), then each param of `entry` at its offset, the value extraction resolved for it: `params` is RenderFrame::surface_params, read from
// material.first_param. A null `entry` (the standard shader, or a shader whose Asset has no interface) packs those
// alone; a param past material.param_count takes the entry's default. CPU only.
[[nodiscard]] MaterialBlock
PackMaterialBlock(const RenderMaterial& material, const gfx::ManifestEntry* entry, std::span<const glm::vec4> params);

} // namespace engine::render
