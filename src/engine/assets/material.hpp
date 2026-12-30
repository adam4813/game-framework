#pragma once

#include <string>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "assets_module.hpp"
#include "engine/core/core.hpp"

// What a surface looks like: a Material, its textures and its surface shader. A model file's materials are Assets made
// of these, and a level's material entities are the same thing. How a drawable finds its material is render's
// (render::RenderWith).
namespace engine::assets {

// Asset Role (ADR 0012, 0013): `material.add<UseShader>(LoadSurfaceShader(world, path))` gives a material its
// Surface Shader, a shader Asset whose AssetPath is the surface shader file. Sits on a material entity (or an entity
// with an inline Material) like the texture roles: exclusive, inherited by prefab instances, and reached through
// render::RenderWith. Level JSON: "shader": {"path": "shaders/x.wgsl"}, with the material's SurfaceInputs and own textures beside
// it. The Renderer draws the material with it.
struct UseShader {
	static constexpr auto kLoad = &LoadSurfaceShader;
};

// One param a material sets on its surface shader, by the name the shader's shaders.json entry gives it. `value` is
// in the param's type (unused components 0; a color in 0..1).
struct SurfaceParam {
	std::string name;
	glm::vec4 value{0.0F};
};

// What a material sets on its surface shader (ADR 0013), beside the UseShader pair: the shader's own flags it turns
// on and the params it gives a value (a param it leaves out takes the manifest's default). Its own textures are Asset
// Roles, `material.add(SurfaceTextureRole(world, "noise"), texture)`. Level JSON:
//
//   "shader": {"path": "shaders/grass.wgsl", "flags": ["WIND"], "textures": {"noise": "textures/n.png"},
//              "params": {"wind": 0.5}}
//
// The loader checks each key against the shader's manifest entry: an unknown flag, texture or param (or a value that
// doesn't fit its param's type) is logged with the material's name and left out.
struct SurfaceInputs {
	std::vector<std::string> flags;
	std::vector<SurfaceParam> params;
};

// Surface appearance shared by every primitive.
struct Material {
	core::Rgba color{.r = 200, .g = 200, .b = 200, .a = 255};
	bool cast_shadow{true};
	bool unlit{false}; // draw the colour as-is, skipping the scene lighting
	// Draw both faces (no back-face culling), lighting the back face with its flipped normal. A model's glTF
	// `doubleSided` materials are double-sided whatever this says; true here makes the whole model double-sided.
	bool double_sided{false};
	// Alpha testing, after glTF's MASK mode: above 0, a texel whose texture alpha is below the cutoff is not drawn
	// (sprite gaps, leaves). 0 is off. Unlike glTF, only the texture's alpha is tested, not the color's or the vertex
	// alpha, so a Translucent cutout keeps its silhouette while they fade it.
	float alpha_cutoff{0.0F};
	// 0 for plastic, wood or stone, 1 for bare metal, which scatters no light and reflects in `color`.
	float metallic{0.0F};
	// 0 is a mirror, 1 is chalk: how wide and dim the highlights are.
	float roughness{0.6F};
	// How far a NormalMap leans the surface: 0 is flat, 1 as the map has it. As glTF's normalTexture.scale.
	float normal_scale{1.0F};
	// How much of an OrmMap's occlusion counts, from 0, none, to 1, all. As glTF's occlusionTexture.strength.
	float occlusion_strength{1.0F};
	// Light the surface gives off, added to what it reflects and, on an unlit surface, to its color. It lights nothing
	// around it. `emissive`'s alpha is ignored; a strength above 1 makes it brighter than white.
	core::Rgba emissive{.r = 0, .g = 0, .b = 0, .a = 255};
	float emissive_strength{1.0F};
};

// Asset Roles for textures (ADR 0012): exclusive relationships from a material (or an entity with an inline Material)
// to an image Asset, registered with RegisterAssetRole. Each pair counts as one user of its texture, which is
// destroyed with its last user. Prefab instances inherit them, and a renderable reaches its material entity's through
// render::RenderWith.
//
//   material.add<assets::Albedo>(assets::LoadTexture(world, path));   // or assets::UsePath<assets::Albedo>(e, path)
//
// The standard surface multiplies each by its Material field, so an EmissiveMap shows only under an `emissive` that isn't
// black. On a model, an entity's own map replaces that map on every part.

// Base color texture. Level JSON: "albedo": {"path": "textures/x.png"}
struct Albedo {
	static constexpr auto kLoad = &LoadTexture;
};
// Tangent-space normal texture, as glTF's: green points up the image. "normal_map": {"path": ...}
struct NormalMap {
	static constexpr auto kLoad = &LoadTexture;
};
// Occlusion (R, of indirect light only), roughness (G) and metalness (B) texture. "orm_map": {"path": ...}
struct OrmMap {
	static constexpr auto kLoad = &LoadTexture;
};
// Emitted color texture. "emissive_map": {"path": ...}
struct EmissiveMap {
	static constexpr auto kLoad = &LoadTexture;
};

// Tag: draw this entity translucent. It skips the opaque passes and draws after all opaque geometry,
// alpha-blended by its Material color's alpha, with depth test on and depth write off. Translucent
// entities are sorted back to front by their distance from the camera, so overlapping ones composite
// correctly per object. Works on every shape: the primitives, UseMesh models (skinned too) and
// runtime meshes. Limits: the sort is per object, not per triangle, so two intersecting translucent
// objects (or one concave model seen through itself) can blend in the wrong order where they overlap.
// Level JSON key: "translucent" (value ignored).
struct Translucent {};

// Registers the types above and their Asset Roles. The AssetsModule calls it.
void RegisterMaterialComponents(const flecs::world& world);

} // namespace engine::assets
