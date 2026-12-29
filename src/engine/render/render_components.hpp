#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"

// Rendering primitives. An entity becomes drawable by combining a spatial::WorldTransform (which
// supplies world-space position/rotation/scale) with exactly one shape component below and a
// Material. Extraction reads the WorldTransform matrix into each DrawItem, so the shape components only describe the
// base dimensions of the primitive.
namespace engine::render {

// Axis-aligned box of the given full extents (before the WorldTransform is applied).
struct CubePrimitive {
	glm::vec3 size{1.0F};
};

// Sphere of the given radius.
struct SpherePrimitive {
	float radius{0.5F};
};

// Flat quad on the local XZ plane with the given full width (x) and depth (y).
struct QuadPrimitive {
	glm::vec2 size{1.0F};
};

// Capsule aligned to the local Y axis: two hemispheres of `radius` separated by `height`.
struct CapsulePrimitive {
	float radius{0.5F};
	float height{1.0F};
};

// Asset Role (ADR 0012): `entity.add<UseMesh>(assets::LoadMesh(world, path))` draws the model file of a mesh Asset,
// which holds the model's local bounds (assets::MeshBounds). Exclusive, inherited by prefab instances, and counted as
// one user of the Asset. With an animation::UseAnimationSet pair too, the model draws skinned.
// Level JSON: "mesh": {"path": "models/x.glb"}.
// A runtime mesh Asset (assets::CreateMesh: vertices built in code, such as a tilemap's baked grid) is drawn the same
// way, `entity.add<UseMesh>(mesh)`, and never skinned.
struct UseMesh {
	static constexpr auto kLoad = &assets::LoadMesh;
};

// Asset Role (ADR 0012, 0013): `material.add<UseShader>(assets::LoadSurfaceShader(world, path))` gives a material its
// Surface Shader, a shader Asset whose AssetPath is the surface shader file. Sits on a material entity (or an entity
// with an inline Material) like the texture roles: exclusive, inherited by prefab instances, and reached through
// RenderWith. Level JSON: "shader": {"path": "shaders/x.wgsl"}, with the material's SurfaceInputs and own textures beside
// it. The Renderer draws the material with it.
struct UseShader {
	static constexpr auto kLoad = &assets::LoadSurfaceShader;
};

// One param a material sets on its surface shader, by the name the shader's shaders.json entry gives it. `value` is
// in the param's type (unused components 0; a color in 0..1).
struct SurfaceParam {
	std::string name;
	glm::vec4 value{0.0F};
};

// What a material sets on its surface shader (ADR 0013), beside the UseShader pair: the shader's own flags it turns
// on and the params it gives a value (a param it leaves out takes the manifest's default). Its own textures are Asset
// Roles, `material.add(assets::SurfaceTextureRole(world, "noise"), texture)`. Level JSON:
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
// to an image Asset, registered with assets::RegisterAssetRole. Each pair counts as one user of its texture, which is
// destroyed with its last user. Prefab instances inherit them, and a renderable reaches its material entity's through
// RenderWith.
//
//   material.add<render::Albedo>(assets::LoadTexture(world, path));   // or assets::UsePath<render::Albedo>(e, path)
//
// The standard surface multiplies each by its Material field, so an EmissiveMap shows only under an `emissive` that isn't
// black. On a model, an entity's own map replaces that map on every part.

// Base color texture. Level JSON: "albedo": {"path": "textures/x.png"}
struct Albedo {
	static constexpr auto kLoad = &assets::LoadTexture;
};
// Tangent-space normal texture, as glTF's: green points up the image. "normal_map": {"path": ...}
struct NormalMap {
	static constexpr auto kLoad = &assets::LoadTexture;
};
// Occlusion (R, of indirect light only), roughness (G) and metalness (B) texture. "orm_map": {"path": ...}
struct OrmMap {
	static constexpr auto kLoad = &assets::LoadTexture;
};
// Emitted color texture. "emissive_map": {"path": ...}
struct EmissiveMap {
	static constexpr auto kLoad = &assets::LoadTexture;
};

// Singleton, authored per level: the light that reaches it from far away in every direction, as a gradient from the
// ground up to the sky (environment_light.hpp says exactly how the colors blend). It doesn't follow the
// DirectionalLight. A world that sets none uses these defaults, and leaving a scene removes it. Level JSON, under
// "singletons":
//
//   "environment": {"sky": [120, 150, 200, 255], "horizon": [150, 150, 150, 255], "ground": [70, 60, 50, 255],
//                   "intensity": 0.5}
//
// or as an image, its EnvironmentImage: "environment": {"image": "textures/sky.hdr", "rotation": 1.5, "draw_background": true}
struct Environment {
	core::Rgba sky{.r = 120, .g = 130, .b = 150, .a = 255}; // straight up
	core::Rgba horizon{.r = 120, .g = 130, .b = 150, .a = 255};
	core::Rgba ground{.r = 120, .g = 130, .b = 150, .a = 255}; // straight down
	float intensity{0.35F}; // at 1, a white surface under white light from everywhere shows as 1
	float rotation{0.0F};   // around the up axis, in radians, as a Transform turns; a gradient looks the same at any
	bool draw_background{false}; // whether it shows behind the scene, in place of the clear color

	// The same light from every direction.
	[[nodiscard]] static constexpr Environment Constant(const core::Rgba color, const float intensity) {
		return {.sky = color, .horizon = color, .ground = color, .intensity = intensity};
	}
};

// The equirectangular Radiance .hdr image the Environment is, in place of its gradient, which stands in while the image has
// no light to give (a missing file, or an 8-bit one, which is logged). The singleton's entity holds it, and leaving a
// scene removes it: `world.entity<Environment>().add<EnvironmentImage>(assets::LoadTexture(world, path))`.
struct EnvironmentImage {
	static constexpr auto kLoad = &assets::LoadTexture;
};

// Singleton, authored per level: how the Frame's light becomes the picture. A world that sets none uses these defaults,
// and leaving a scene removes it (and Environment), so the next scene doesn't inherit it. Unlit colors, 3D lines, the
// clear color, the 2D list and the UI don't change with `exposure`. Level JSON, under "singletons":
//
//   "post_process": {"exposure": 0.5, "tone_desaturation": 0.0, "bloom": 0.04}
struct PostProcess {
	// Stops (EV) the scene's light is brightened by: 1 doubles it, -1 halves it. Clamped to +-kMaxExposure.
	float exposure{0.0F};
	// How far light too bright for the screen moves toward white, 0 or more (Khronos' own curve uses 0.15). Above 0, a
	// bright saturated unlit color, line or clear color comes out paler than authored.
	float tone_desaturation{0.0F};
	// The share of the 3D picture's light, 0 to 1, that is spread around it, so bright and emissive surfaces glow. 0 costs
	// nothing. It touches everything 3D, unlit colors included: set 0 where they must be exactly as authored.
	float bloom{0.04F};
};
// The largest PostProcess::exposure either way: past it the color target's half floats lose the darkest or brightest
// unlit colors.
inline constexpr float kMaxExposure = 8.0F;

// Singleton, reflected: the exposure debug view, off by default. The System Stats panel switches it.
struct ExposureDebug {
	bool false_color{false}; // color the 3D picture by how bright its light is (bands in the render README)
};

// Directional light (like the sun): parallel rays travelling along `direction`. The one with the lowest entity id
// shades, and casts shadows when its `casts_shadows` is on. At intensity 1 a white, rough surface facing it shows as 1.
struct DirectionalLight {
	glm::vec3 direction{-0.5F, -1.0F, -0.35F}; // direction the light travels
	core::Rgba color{.r = 255, .g = 244, .b = 214, .a = 255};
	float intensity{1.0F};
	bool casts_shadows{true};
	float shadow_distance{80.0F}; // how far from the camera its shadows reach, in meters; shorter is sharper
};

// A local light at the entity's WorldTransform position, adding diffuse and specular on top of the environment and
// directional terms. Attenuation is 1 / (constant + linear*d + quadratic*d^2); the defaults fade out over about
// 50 m. `range` is where the light ends: it falls off smoothly to zero there, and nothing farther is lit or pays for
// the light. 0 derives it from the other terms (EffectiveRange). A scene can hold any number; the frame's budgets are
// kMaxVisibleLights and kMaxLightsPerCluster (light_clusters.hpp).
struct PointLight {
	core::Rgba color{.r = 255, .g = 255, .b = 255, .a = 255};
	float intensity{1.0F};
	float constant{1.0F};
	float linear{0.09F};
	float quadratic{0.032F};
	float range{0.0F};
	bool casts_shadows{false}; // as many as RenderSettings::max_shadowed_lights do at once; six maps each
};

// A PointLight that shines only in a cone along the entity's WorldTransform forward (-Z), or toward its LookAt target.
// The angles are in degrees from the cone's axis to its side, half of what a Camera's `fov` measures: full light within
// `inner_angle`, fading to none at `outer_angle`. They are drawn as EffectiveCone (spot_cone.hpp) limits them. It
// shares the point lights' budgets, and costs what a PointLight of its range does however narrow the cone.
struct SpotLight {
	core::Rgba color{.r = 255, .g = 255, .b = 255, .a = 255};
	float intensity{1.0F};
	float constant{1.0F};
	float linear{0.09F};
	float quadratic{0.032F};
	float range{0.0F};
	float inner_angle{20.0F};
	float outer_angle{30.0F};
	bool casts_shadows{false}; // as many as RenderSettings::max_shadowed_lights do at once
};

// Relationship: links a renderable entity to a dedicated material entity that carries Material,
// optionally an Albedo texture, and optionally a UseShader surface shader. Registered with flecs::Exclusive so each entity
// can target at most one material at a time. Usage:
//
//   auto mat = world.entity("Material::MyObject")
//       .set<Material>({.color = colors::Accent})
//       .add<Albedo>(assets::LoadTexture(world, "textures/foo.png"));
//   object.add<RenderWith>(mat);
//
// Extraction accepts both this relationship pattern and the legacy inline-component pattern
// (Material + optional Albedo directly on the renderable entity), so
// particles and other entities that mutate their material per-frame can continue to use either.
struct RenderWith {};

// Camera projection mode. Perspective uses a vertical field of view; Orthographic uses a fixed
// world-space view height (Camera::ortho_size) for a foreshortened, scale-independent look.
// Default (int) underlying type: Flecs enum reflection reads 4 bytes, so a narrower type would
// serialize the padding after it.
enum class Projection { Perspective, Orthographic };

// Camera projection attributes plus the world up vector. Perspective cameras use `fov`;
// orthographic cameras use `ortho_size` (the vertical view height in world units). `aspect_ratio`,
// `near_plane`, and `far_plane` apply to both modes.
struct Camera {
	glm::vec3 up{0.0F, 1.0F, 0.0F};
	float fov{60.0F};
	float aspect_ratio{16.0F / 9.0F};
	float near_plane{0.1F};
	float far_plane{100.0F};
	Projection projection{Projection::Perspective};
	float ortho_size{20.0F};
};

// Relationship: `camera.add<LookAt>(target)` aims a camera or a SpotLight at `target`'s WorldTransform position.
// Exclusive: it looks at exactly one entity. Consumed by ExtractView, ExtractLights and ScreenProjector; the entity's own
// transform doesn't turn.
struct LookAt {};

// Relationship: `camera.add<FollowTarget>(target)` names the entity a CameraFollow camera tracks. Exclusive: a
// camera follows exactly one entity. Any entity works, with no tag query; a camera without a target (or whose target
// has no WorldTransform) stays where it is.
struct FollowTarget {};

// Moves its entity's Transform to `target's WorldTransform position + offset` every frame, in PreStore after
// TransformPropagation, so the camera sees the target's position from the same frame (no one-frame lag).
// The target is the `FollowTarget` relationship. `smoothing` is the exponential time constant in seconds
// (0 = land on the exact offset); the approach is frame-rate independent. With `use_bounds`, the camera position is
// clamped to the box [bounds_min, bounds_max]. Only the position is written, in world space, so the camera entity
// should be a root (unparented). Pausable. Level JSON: `"camera_follow"` plus the `"follow_target"` ref.
struct CameraFollow {
	glm::vec3 offset{0.0F};
	float smoothing{0.0F};
	bool use_bounds{false};
	glm::vec3 bounds_min{0.0F};
	glm::vec3 bounds_max{0.0F};
};

// Tag: draw this entity translucent. It skips the opaque passes and draws after all opaque geometry,
// alpha-blended by its Material color's alpha, with depth test on and depth write off. Translucent
// entities are sorted back to front by their distance from the camera, so overlapping ones composite
// correctly per object. Works on every shape: the primitives, UseMesh models (skinned too) and
// runtime meshes. Limits: the sort is per object, not per triangle, so two intersecting translucent
// objects (or one concave model seen through itself) can blend in the wrong order where they overlap.
// Level JSON key: "translucent" (value ignored).
struct Translucent {};

// Tag: hide this entity and its whole ChildOf subtree. Extraction drops every DrawItem of a hidden entity or of one
// under it (shapes, models, particles: every draw path) and every light, so hidden things cast no shadows and emit no
// light. Rendering only: systems, physics, audio, UI widgets (which keep their own visibility) and the LineQueue are
// untouched. Flecs's Disabled is the other way round: it skips systems, and rendering doesn't inherit it, so a disabled
// parent's children still draw. Toggling it rematches extraction's cached queries once, on the next Frame.
// Level JSON key: "hidden" (value ignored). Scripts: SetHidden(entity, bool).
struct Hidden {};

// A sprite atlas (texture sheet with uniform or irregular tile layout).
// Carries the atlas image path and its pixel dimensions. Entities that ARE a sprite atlas also
// carry an Albedo texture and Material directly — the atlas entity is the material entity.
//
// JSON level loader key: "sprite_atlas" (registered by the module that uses it, e.g. tilemap).
struct SpriteAtlas {
	std::string texture_path;
	uint32_t image_width_px{128};
	uint32_t image_height_px{256};
};

// Relationship: `consumer.add<UseSpriteAtlas>(atlas_entity)` pairs a consumer with a sprite-atlas
// entity. The atlas entity carries SpriteAtlas + Albedo + Material; an observer
// wires consumer.add<RenderWith>(atlas_entity) so the render system uses it as the material source.
// Not exclusive — multiple tilemaps/sprites can share one atlas.
// JSON: "refs": { "use_sprite_atlas": "AtlasEntityName" }
struct UseSpriteAtlas {};

} // namespace engine::render
