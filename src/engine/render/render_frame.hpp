#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/assets/assets_components.hpp"
#include "engine/core/core.hpp"
#include "engine/draw2d/draw2d.hpp"
#include "engine/gfx/shaders/shader_manifest.hpp"
#include "engine/window/window_components.hpp"
#include "line_queue.hpp"
#include "render_components.hpp"
#include "render_settings.hpp"
#include "spot_cone.hpp"

struct ImDrawData; // Dear ImGui's draw lists for one frame; only the debug UI and the Renderer look inside

// The whole Frame as plain data (ADR 0010). Each Frame, extraction rebuilds the RenderFrame singleton from the world, and
// App hands it to Renderer::Render, the one call that crosses the seam. Extraction never culls: every drawable entity is in `draws`, seen
// or not, so a pass with another view (a shadow) still finds an off-screen caster.
namespace engine::render {

// What a DrawItem draws. The analytic shapes keep their own size in DrawItem::shape_size, out of the transform.
enum class DrawShape { Mesh, Cube, Sphere, Quad, Capsule };

// DrawItem::flags bits.
namespace draw_flags {
inline constexpr uint32_t kCastsShadow = 1U << 0U;
inline constexpr uint32_t kDoubleSided = 1U << 1U;
inline constexpr uint32_t kTranslucent = 1U << 2U; // the Translucent tag: blended, sorted by the Renderer
inline constexpr uint32_t kUnlit = 1U << 3U;
} // namespace draw_flags

// DrawItem::extra when the item has no skins entry.
inline constexpr uint32_t kNoExtra = std::numeric_limits<uint32_t>::max();
// DrawItem::part_material when the item has no material Asset of its own: a shape, a runtime mesh's part, or a model
// part whose glTF primitive names no material.
inline constexpr uint32_t kNoPartMaterial = std::numeric_limits<uint32_t>::max();

// A world-space bounding sphere.
struct DrawBounds {
	glm::vec3 center{0.0F};
	float radius{0.0F};
};

// One thing to draw: a shape, or one part of a mesh, with its material, placed in the world, belonging to one entity.
struct DrawItem {
	DrawShape shape{DrawShape::Mesh};
	// The shape's own size, applied before `transform`: a Cube's full extents; a Sphere's radius on every axis; a
	// Quad's width and depth as (x, 0, z); a Capsule's (radius, height, radius). Zero for a Mesh.
	glm::vec3 shape_size{0.0F};
	flecs::entity_t mesh{0};   // the UseMesh target (a mesh Asset, with generation) when shape is Mesh, else 0
	uint32_t material{0};      // index into RenderFrame::materials: the entity's material
	glm::mat4 transform{1.0F}; // the entity's WorldTransform matrix; mirroring is read from it
	DrawBounds bounds{};       // around the shape or the mesh part, in world space
	// draw_flags bits: the entity's material's, plus kTranslucent for a model part whose glTF material blends.
	uint32_t flags{0};
	flecs::entity_t entity{0}; // the drawn entity, with generation
	uint32_t part{0};          // the mesh part (sub-mesh), its index in the mesh's MeshParts; 0 for a shape
	// Index into RenderFrame::skins for a posed model (every part of one model shares its entry), else kNoExtra. A
	// posed model's parts are bounded by its posed sphere, not their bind-pose boxes.
	uint32_t extra{kNoExtra};
	// Index into RenderFrame::materials of a model part's own material Asset (`<file>#material/<name>`), else
	// kNoPartMaterial. The part draws with MaterialForPart(materials[material], materials[part_material])
	// (part_material.hpp).
	uint32_t part_material{kNoPartMaterial};
};

// A material as the Renderer reads it: the Material fields and the Asset ids of its roles (0 for none). With a surface
// shader whose Asset has a SurfaceInterface, also what the material sets on it: `own_flags` (bit i for the entry's
// flags[i]), `textures` (the Asset of each of the entry's own textures, in its order; 0 for one the material leaves
// unset), and its params: `param_count` values from RenderFrame::surface_params[first_param], one per param of the
// entry in its order, the material's or else the default. Copies, not pointers into the world: a scene switch can
// destroy the material between extraction and the Renderer. PackMaterialBlock lays the params out.
struct RenderMaterial {
	assets::Material fields{};
	flecs::entity_t albedo{0};
	flecs::entity_t normal_map{0};
	flecs::entity_t orm_map{0};
	flecs::entity_t emissive_map{0};
	flecs::entity_t surface_shader{0};
	uint32_t own_flags{0};
	std::array<flecs::entity_t, gfx::kMaxMaterialTextures> textures{};
	uint32_t first_param{0};
	uint32_t param_count{0};
};

// A skinned model's pose, one entry per model however many parts it has: `entity` is the drawn entity, with generation,
// which the Renderer keys the model's posed vertices by. Its joints' model-space matrices
// (animation::SkeletonPose, posed by PoseSkeletons) are `joint_count` entries of RenderFrame::joint_matrices from
// `joint_offset`, in the skin's joint order; `pose_version` changes only when they do, so a Renderer re-skins only a
// changed pose. A model with no skin, or not yet posed, has no entry and draws in its bind pose.
struct SkinPose {
	flecs::entity_t entity{0};
	flecs::entity_t mesh{0}; // the UseMesh target (a mesh Asset, with generation)
	uint32_t joint_offset{0};
	uint32_t joint_count{0};
	uint32_t pose_version{0};
};

// A joint's model-space affine matrix as three rows (the transpose of its first three rows): column i of the glm
// matrix is row i of the joint's matrix, so a shader reads it as three vec4 rows, the last column the translation.
using JointMatrix = glm::mat3x4;

// The JointMatrix of the 4x4 affine `m` (its last row, (0, 0, 0, 1), is dropped).
[[nodiscard]] inline JointMatrix ToJointMatrix(const glm::mat4& m) { return JointMatrix{glm::transpose(m)}; }

// The depths every Renderer draws a view between, for either projection, whatever planes the Camera component gives
// (those bound only what the view's `proj` was built with).
constexpr float kClipNear = 0.01F;
constexpr float kClipFar = 1000.0F;

// A camera's viewpoint. `id` is the camera entity, stable from Frame to Frame.
struct View {
	flecs::entity_t id{0};
	glm::mat4 view{1.0F};
	glm::mat4 proj{1.0F};
	Projection projection{Projection::Perspective};
	glm::ivec4 viewport{0};    // x, y, width, height in pixels of the target
	flecs::entity_t target{0}; // what the view draws into; 0 is the Canvas
};

enum class LightKind { Directional, Point, Spot };

// Which light of the world this is: an entity can have one of each kind.
struct LightKey {
	flecs::entity_t id{0};
	LightKind kind{LightKind::Point};
	auto operator<=>(const LightKey&) const = default;
};

// One light, in the units it was authored in. A point or spot light's `range` is EffectiveRange (its authored range, or
// the one derived from its attenuation when that is 0), and a spot light's angles are its EffectiveCone.
struct RenderLight {
	LightKind kind{LightKind::Point};
	flecs::entity_t id{0};
	glm::vec3 position{0.0F};  // point and spot lights
	glm::vec3 direction{0.0F}; // directional and spot lights: the direction the light travels (a spot's is unit length)
	core::Rgba color{};
	float intensity{1.0F};
	float range{0.0F};           // point and spot lights
	glm::vec3 attenuation{0.0F}; // point and spot lights: constant, linear, quadratic
	SpotCone cone{};             // spot lights
	bool casts_shadows{false};
	float shadow_range{0.0F}; // point and spot lights: how far their shadow maps reach, `range` when that's farther
	float shadow_distance{DirectionalLight{}.shadow_distance}; // directional: how far from the camera shadows reach

	[[nodiscard]] LightKey Key() const { return {.id = id, .kind = kind}; }
};

// The world's Environment, or its defaults when the world sets none. The Renderer caches what it derives from the other
// fields under `version`, which extraction raises whenever one of them but `intensity` and `draw_background` differs from
// the last Frame's. A Frame built by hand keeps to that itself.
struct RenderEnvironment {
	core::Rgba sky{Environment{}.sky};
	core::Rgba horizon{Environment{}.horizon};
	core::Rgba ground{Environment{}.ground};
	float intensity{Environment{}.intensity};
	float rotation{Environment{}.rotation};
	bool draw_background{Environment{}.draw_background};
	flecs::entity_t image{0};  // the EnvironmentImage, listed in `assets`; 0 for the gradient
	uint32_t image_version{0}; // its ImageData's
	uint32_t version{0};

	bool operator==(const RenderEnvironment&) const = default;
};

// One live Asset. `data` points at the kind's CPU data, valid only until the Frame's next extraction: ImageData for a
// Texture, MeshData for a runtime Mesh (null for a model file), AnimationClips for an Animation, FontMetrics for a
// Font, SurfaceInterface for a Shader, null for the rest. What an Asset points at is a Sparse component, so Assets
// tagged, added or destroyed before the draw don't move the others' data. A Mesh's `parts` is its MeshParts, and a
// model file's `model` its MeshAsset (null for a runtime mesh, or a model file that failed to load). `path` is null for
// a runtime Asset. `version` is ImageData's, MeshData's or SurfaceInterface's, else 0: a model file's data never changes
// while its Asset lives.
struct FrameAsset {
	flecs::entity_t id{0};
	assets::AssetType kind{assets::AssetType::Texture};
	uint32_t version{0};
	const void* data{nullptr};
	const std::string* path{nullptr};
	const assets::MeshAsset* model{nullptr};
	const assets::MeshParts* parts{nullptr};
};

// What the Frame is drawn with beyond its items. Kept from Frame to Frame (Clear leaves it); the Renderer clears the
// Canvas to `clear_color`.
struct FrameSettings {
	core::Rgba clear_color{core::colors::Background};
	// The RenderSettings singleton's, in range.
	uint32_t msaa_samples{kMsaaSamples}; // 1 or 4
	uint32_t shadow_cascades{kMaxShadowCascades};
	uint32_t shadow_map_size{kDefaultShadowMapSize};
	uint32_t shadow_atlas_size{kDefaultShadowAtlasSize};
	uint32_t max_shadowed_lights{static_cast<uint32_t>(RenderSettings{}.max_shadowed_lights)};
	bool depth_prepass{RenderSettings{}.depth_prepass};
	bool color_cascades{false}; // the ShadowDebug singleton's
	bool false_color{false};    // the ExposureDebug singleton's
	// The Canvas size in its own units (the window::Canvas singleton's), which views' viewports and the 2D list are in.
	// The Renderer fits it into the window's pixels (window::FitCanvas).
	window::Canvas canvas{};
};

// Singleton: the Frame. Reused from Frame to Frame (vectors cleared, capacity kept). The first OnStore system clears it,
// and it fills in this order: the 3D extraction systems (OnStore) in query order, `lines` moved from LineQueue (OnStore),
// `canvas` moved from the draw2d::DrawList (OnUIFlush), and `debug_ui` (OnDebugUI). Lights are complete and unsorted; `views`
// holds the first Camera's only. Not reflected: it is a per-Frame buffer of thousands of items, not state to inspect.
struct RenderFrame {
	std::vector<View> views;
	std::vector<DrawItem> draws;
	std::vector<RenderMaterial> materials;
	std::vector<glm::vec4> surface_params; // every material's surface shader params, one run per RenderMaterial
	std::vector<SkinPose> skins;
	std::vector<JointMatrix> joint_matrices; // every skin's joints, one run per SkinPose
	std::vector<RenderLight> lights;
	RenderEnvironment environment{}; // kept from Frame to Frame (Clear leaves it), since `version` counts its changes
	PostProcess post_process{}; // the world's, in range, or the defaults when it sets none; in menus too
	std::vector<FrameAsset> assets;
	std::vector<Line3D> lines;             // world-space lines, depth-tested in the first view
	std::vector<draw2d::DrawCommand> canvas; // the 2D list in paint order: (layer, seq) ascending
	const ImDrawData* debug_ui{nullptr};   // the debug UI's frame, null while it is hidden or compiled out
	FrameSettings settings{};

	void Clear() {
		views.clear();
		draws.clear();
		materials.clear();
		surface_params.clear();
		skins.clear();
		joint_matrices.clear();
		lights.clear();
		post_process = {};
		assets.clear();
		lines.clear();
		canvas.clear();
		debug_ui = nullptr;
	}
};

} // namespace engine::render
