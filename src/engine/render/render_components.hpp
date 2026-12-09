#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/core/core.hpp"
#include "engine/platform/platform.hpp"

// Rendering primitives. An entity becomes drawable by combining a spatial::WorldTransform (which
// supplies world-space position/rotation/scale) with exactly one shape component below and a
// Material. The render systems read the WorldTransform matrix and hand it to the platform's 3D
// draw calls, so the shape components only describe the base dimensions of the primitive.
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
struct UseMesh {};

// Asset Role (ADR 0012, 0013): `material.add<UseShader>(assets::LoadSurfaceShader(world, path))` gives a material its
// Surface Shader, a shader Asset whose AssetPath is the surface shader file. Sits on a material entity (or an entity
// with an inline Material) like the texture roles: exclusive, inherited by prefab instances, and reached through
// RenderWith. Level JSON: "shader": {"path": "shaders/x.wgsl"}. Data only for now: the raylib backend draws every
// material with its built-in shaders, picked by the Material fields, and ignores the surface shader.
struct UseShader {};

// Surface appearance shared by every primitive.
struct Material {
	core::Rgba color{.r = 200, .g = 200, .b = 200, .a = 255};
	bool wireframe{false};
	bool cast_shadow{true};
	bool unlit{false}; // draw the colour as-is, skipping the scene lighting
	// Draw both faces (no back-face culling), lighting the back face with its flipped normal. A model's glTF
	// `doubleSided` materials are double-sided whatever this says; true here makes the whole model double-sided.
	bool double_sided{false};
	// Alpha testing, like glTF's MASK mode: above 0, a texel whose texture alpha is below the cutoff is not drawn
	// (sprite gaps, leaves). 0 is off. Only the texture's alpha is tested, so a Translucent cutout keeps its silhouette
	// while the color and vertex alpha still fade it.
	float alpha_cutoff{0.0F};
};

// Asset Roles for textures (ADR 0012): exclusive relationships from a material (or an entity with an inline Material)
// to an image Asset, registered with assets::RegisterAssetRole. Each pair counts as one user of its texture, which is
// destroyed with its last user. Prefab instances inherit them, and a renderable reaches its material entity's through
// RenderWith.
//
//   material.add<render::Albedo>(assets::LoadTexture(world, path));   // or assets::UseTexture<render::Albedo>(e, path)
//
// Only Albedo is drawn today; the other three are carried for the material data to come.
struct Albedo {};      // base color texture. Level JSON: "albedo": {"path": "textures/x.png"}
struct NormalMap {};   // tangent-space normal texture
struct OrmMap {};      // occlusion (R), roughness (G) and metalness (B) texture
struct EmissiveMap {}; // emitted color texture

// Runtime singleton: the drawing side's GPU copy of each image Asset, until the Renderer takes it over. Each Frame,
// SyncTextureCache uploads an image it hasn't seen, rewrites one whose version moved, and frees the textures of Assets
// that are gone. The draw systems and the UI flush only read it, to turn an image Asset into a platform texture handle.
struct TextureCache {
	struct Entry {
		int handle{-1};
		uint32_t version{0};
		int width{0}; // the size uploaded: a version of another size uploads afresh
		int height{0};
		platform::TextureSampler sampler{}; // the sampler uploaded with: another one uploads afresh
		uint64_t seen{0};                   // the sync pass that last found this Asset alive
	};
	std::unordered_map<flecs::entity_t, Entry> entries;
	uint64_t pass{0};

	// The platform texture uploaded for image Asset `texture`, or -1 when it has none (no Asset, not synced yet, or a
	// file that failed to load).
	[[nodiscard]] int HandleOf(const flecs::entity_t texture) const {
		const auto it = entries.find(texture);
		return it == entries.end() ? -1 : it->second.handle;
	}
};

// Runtime singleton: the drawing side's GPU copy of each runtime mesh Asset (assets::MeshData), until the Renderer
// takes it over. Each Frame, SyncDynamicMeshCache uploads a mesh it hasn't seen, rewrites the colors and UVs of one
// whose version moved, and frees the GPU meshes of Assets that are gone. The draw systems only read it.
struct DynamicMeshCache {
	struct Entry {
		int handle{-1}; // -1 when the platform refused the mesh (empty, or too many vertices)
		uint32_t version{0};
		uint64_t seen{0}; // the sync pass that last found this Asset alive
	};
	std::unordered_map<flecs::entity_t, Entry> entries;
	uint64_t pass{0};

	// The platform dynamic-mesh handle uploaded for `mesh`, or -1 when it has none (not a runtime mesh, not synced
	// yet, or refused).
	[[nodiscard]] int HandleOf(const flecs::entity_t mesh) const {
		const auto it = entries.find(mesh);
		return it == entries.end() ? -1 : it->second.handle;
	}
};

// Runtime singletons: the drawing side's copy of each mesh and animation-set Asset, until the Renderer takes them
// over. Each Frame, SyncMeshCache / SyncAnimationSetCache load an Asset they haven't seen through the platform, by its
// AssetPath, and free what belongs to Assets that are gone. The draw systems only read them, to turn a UseMesh /
// UseAnimationSet target into a platform handle.
struct LoadedAssetCache {
	struct Entry {
		int handle{-1};   // -1 when the platform failed to load it
		uint64_t seen{0}; // the sync pass that last found this Asset alive
	};
	std::unordered_map<flecs::entity_t, Entry> entries;
	uint64_t pass{0};

	// The platform handle loaded for `asset`, or -1 when it has none (no Asset, not synced yet, or a failed load).
	[[nodiscard]] int HandleOf(const flecs::entity_t asset) const {
		const auto it = entries.find(asset);
		return it == entries.end() ? -1 : it->second.handle;
	}
};
struct MeshCache : LoadedAssetCache {};
struct AnimationSetCache : LoadedAssetCache {};
// The platform font SyncFontCache loaded for each font Asset with a file (Platform::LoadFont), read by the UI flush. The
// engine's own font has no file, so it has no handle and draws in the platform's built-in font until the Renderer.
struct FontCache : LoadedAssetCache {};

// Ambient light singleton: a uniform base illumination applied to every lit surface so shadowed
// faces never go fully black. Set one on the world.
struct AmbientLight {
	core::Rgba color{.r = 120, .g = 130, .b = 150, .a = 255};
	float intensity{0.35F};
};

// Directional light (like the sun): parallel rays travelling along `direction`. The first entity
// carrying one drives Phong shading and, when `casts_shadows` is set, planar projected shadows
// onto the plane y = `shadow_ground_y`.
struct DirectionalLight {
	glm::vec3 direction{-0.5F, -1.0F, -0.35F}; // direction the light travels
	core::Rgba color{.r = 255, .g = 244, .b = 214, .a = 255};
	float intensity{1.0F};
	float specular_strength{0.4F};
	float shininess{24.0F};
	bool casts_shadows{true};
	float shadow_ground_y{0.0F};
	core::Rgba shadow_color{.r = 10, .g = 12, .b = 16, .a = 120};
};

// A local light at the entity's WorldTransform position, adding diffuse and specular on top of the ambient and
// directional terms. Attenuation is 1 / (constant + linear*d + quadratic*d^2); the defaults fade out over about
// 50 m. `range` is where the light ends: it falls off smoothly to zero there, and nothing farther is lit or pays for
// the light. 0 derives it from the other terms (EffectiveRange). A scene can hold any number; the frame's budgets are
// platform::kMaxVisibleLights and kMaxLightsPerCluster. No shadows.
struct PointLight {
	core::Rgba color{.r = 255, .g = 255, .b = 255, .a = 255};
	float intensity{1.0F};
	float constant{1.0F};
	float linear{0.09F};
	float quadratic{0.032F};
	float range{0.0F};
};

// Singleton: which light budgets have been logged as exceeded, so RenderLightingUpload logs each once instead of every
// frame. A budget is armed again when the scene holds too few lights to exceed it.
struct PointLightOverflowLog {
	bool warned_visible{false};
	bool warned_cluster{false};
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
// Render systems accept both this relationship pattern and the legacy inline-component pattern
// (Material + optional Albedo + optional UseShader directly on the renderable entity), so
// particles and other entities that mutate their material per-frame can continue to use either.
struct RenderWith {};

// Sphere frustum cull for positioned entities (e.g. individual upright sprites): the entity isn't drawn when a
// sphere of this radius around its WorldTransform position is outside the camera frustum.
// On a static opaque UseMesh model it replaces the bounds the model is culled by otherwise; set it larger than the
// model to keep an off-screen caster's shadow. Dynamic, skinned and translucent entities without this component are
// never position-culled (e.g. the tilemap ring-buffer mesh and the streaming world-object layer).
struct FrustumCullRadius {
	float radius{2.0F};
};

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

// Relationship: `camera.add<LookAt>(target)` aims the camera at `target`'s WorldTransform position.
// Exclusive — a camera looks at exactly one entity. Consumed by Render3DBegin and the debug renderer.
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

// A sprite atlas (texture sheet with uniform or irregular tile layout).
// Carries the atlas image path and its pixel dimensions. Entities that ARE a sprite atlas also
// carry an Albedo texture, Material, and UseShader directly — the atlas entity is the material entity.
//
// JSON level loader key: "sprite_atlas" (registered by the module that uses it, e.g. tilemap).
struct SpriteAtlas {
	std::string texture_path;
	uint32_t image_width_px{128};
	uint32_t image_height_px{256};
};

// Relationship: `consumer.add<UseSpriteAtlas>(atlas_entity)` pairs a consumer with a sprite-atlas
// entity. The atlas entity carries SpriteAtlas + Albedo + Material + UseShader; an observer
// wires consumer.add<RenderWith>(atlas_entity) so the render system uses it as the material source.
// Not exclusive — multiple tilemaps/sprites can share one atlas.
// JSON: "refs": { "use_sprite_atlas": "AtlasEntityName" }
struct UseSpriteAtlas {};

} // namespace engine::render
