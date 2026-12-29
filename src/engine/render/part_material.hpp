#pragma once

#include "render_frame.hpp"

namespace engine::render {

// What one part of a model draws with (render phase 2, #149 section 5, the glTF overrides): the part's own material
// Asset (`<file>#material/<name>`, from the file) under its entity's material.
// - The entity's color multiplies the part's base color, channel by channel.
// - The entity's texture maps (albedo, normal, ORM, emissive) replace the part's; a map the entity lacks is the part's.
// - double_sided and unlit are on when either sets them; cast_shadow only when both do.
// - The entity's alpha_cutoff, when above 0, replaces the part's.
// - metallic, roughness and the two emissive fields are the part's: the entity's can't be told from their defaults.
// - The entity's surface shader replaces the part's, with what the material sets on it (flags, own textures,
//   params).
// Changing one part of every entity is an edit of its material Asset; per-entity, per-part overrides wait for a game
// that needs them.
[[nodiscard]] RenderMaterial MaterialForPart(const RenderMaterial& entity, const RenderMaterial& part);

// The material `item` draws with: MaterialForPart of its entity's material and its part's material Asset, or the
// entity's alone when it has no part material. Call it only for an item whose `material` is in range.
[[nodiscard]] RenderMaterial DrawnMaterial(const RenderFrame& frame, const DrawItem& item);

} // namespace engine::render
