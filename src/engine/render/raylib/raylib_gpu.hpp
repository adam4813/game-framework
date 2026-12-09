#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>
#include <raylib.h>

#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"
#include "engine/render/asset_cache.hpp"
#include "engine/render/light_clusters.hpp"
#include "engine/render/render_batch.hpp"
#include "engine/render/render_frame.hpp"

// The RaylibRenderer's GPU side (ADR 0010): the raylib resources it draws with and the draws themselves. Internal to
// engine/render/raylib/, the one place raylib's headers are included from a header. The RaylibRenderer owns one
// RaylibGpu; raylib has one GL context, so a process has one of each.
namespace engine::render {

// The built-in unit primitives a shape draws as, indexing RaylibGpu::units and RaylibGpu::instanced_units.
enum UnitMesh : uint8_t { kCubeMesh, kSphereMesh, kPlaneMesh, kCylinderMesh, kUnitMeshCount };

// A color as the shaders take it, with its intensity in w.
[[nodiscard]] glm::vec4 ToShaderColor(const core::Rgba& c, float w);

// Turns depth writes off for the draws inside its scope when `material.depth_write` is false (the translucent pass):
// they still test depth but leave it untouched, so a blended surface neither hides what draws after it nor disturbs
// the opaque depth. It flushes rlgl's queued geometry on entry and exit so the toggle brackets exactly these draws.
// With depth writes on it does nothing.
class DepthWriteScope {
public:
	explicit DepthWriteScope(const DrawMaterial& material);
	~DepthWriteScope();
	DepthWriteScope(const DepthWriteScope&) = delete;
	DepthWriteScope& operator=(const DepthWriteScope&) = delete;

private:
	bool off;
};

// One program's uniforms from lighting.glsl. A uniform the program doesn't use stays at -1 and is skipped.
struct LightingLocs {
	int light_dir = -1;
	int light_color = -1;
	int ambient = -1;
	int view_pos = -1;
	int view_forward = -1;
	int specular = -1;
	int shininess = -1;
	int point_light_count = -1;
	int cluster_grid = -1;
	int cluster_tile = -1;
	int cluster_slice = -1;

	// Looks the uniforms up and points the program's light samplers at their texture units.
	void Resolve(const Shader& shader);
	void UploadCamera(const Shader& shader, glm::vec3 position, glm::vec3 forward) const;
	// The directional light `sun`, the ambient light and the clustered point lights' grid.
	void Upload(
		const Shader& shader,
		const RenderLight& sun,
		const RenderEnvironment& environment,
		int visible_lights
	) const;
};

// One lit program (lit.fs over a vertex stage), its uniform locations, its shared material and the Frame's shadow state.
struct LitState {
	bool ready = false;
	Shader shader{};
	::Material material{}; // shared material; diffuse color/texture swapped per draw
	Texture2D white{};     // 1x1 white fallback so untextured primitives stay flat-colored

	// Custom uniform locations (matModel/matNormal/mvp/colDiffuse/texture0 are bound by raylib).
	LightingLocs lighting;
	int loc_shadow_pass = -1;
	int loc_shadow_color = -1;
	int loc_unlit = -1;
	int loc_alpha_cutoff = -1;

	bool shadows_enabled = false;
	glm::mat4 shadow_matrix{1.0f};
};

// The instanced variant of the lit program: its vertex stage reads the model matrix and color from per-instance vertex
// attributes, so many copies of one mesh draw in a single call.
struct InstancedState {
	bool ready = false;
	Shader shader{};

	// Custom vertex-attribute locations for the per-instance data (queried after link).
	int attr_transform = -1; // "instanceTransform" (mat4 → occupies attr_transform .. +3)
	int attr_color = -1;     // "instanceColor" (vec4)

	// Uniform locations. mvp/colDiffuse/texture0 are bound by raylib; the rest match lit.fs/vs.
	int loc_mvp = -1;
	int loc_col_diffuse = -1;
	LightingLocs lighting;
	int loc_shadow_pass = -1;
	int loc_shadow_color = -1;
	int loc_shadow_matrix = -1;
	int loc_unlit = -1;
	int loc_alpha_cutoff = -1;
};

// A mesh that can be GPU-instanced: its geometry plus persistent per-instance VBOs (transform + color) attached to the
// mesh VAO, grown on demand.
struct RenderMesh {
	Mesh mesh{};
	unsigned int transform_vbo = 0;
	unsigned int color_vbo = 0;
	int instance_capacity = 0;
};

// Skeletal animation set: all clips of one model file. raylib resamples every clip to a fixed 17 ms frame step. Clip
// names and durations come from the animation-set Asset (read with cgltf), not from here.
struct SkeletalSet {
	ModelAnimation* clips = nullptr;
	int count = 0;
};

constexpr int kMaxSkinningBones = 64; // keep in sync with MAX_BONES in lit_skinned.vs

class RaylibGpu {
public:
	// Needs the GL context: construct it once the window is open, destroy it before the window closes.
	RaylibGpu();
	~RaylibGpu();
	RaylibGpu(const RaylibGpu&) = delete;
	RaylibGpu& operator=(const RaylibGpu&) = delete;

	// ── Assets (raylib_gpu.cpp). Each returns a handle into its table, -1 for nothing; a freed slot is emptied, never
	// reused, so a stale handle stays a safe no-op. ──

	// An image's pixels as a texture read with its sampler. -1 for an image with no pixels (a file that failed to load:
	// drawn untextured) or one the GPU refused.
	int UploadImage(const assets::ImageData& image);
	// Rewrites texture `handle`'s pixels from an image of the same size.
	void UpdateImage(int handle, const assets::ImageData& image);
	void UnloadTexture(int handle);
	// A model file, routed through the lit shader. -1 when the file holds no meshes.
	int LoadModelFile(const std::string& path);
	void UnloadModel(int handle);
	// A runtime mesh. -1 for an empty mesh or one past the 16-bit index limit (CreateMesh has logged it).
	int UploadRuntimeMesh(const assets::MeshData& data);
	// Rewrites a runtime mesh's colors and UVs (its positions and indices are fixed for its life).
	void UpdateRuntimeMesh(int handle, const assets::MeshData& data);
	void UnloadRuntimeMesh(int handle);
	int LoadAnimationSet(const std::string& path);
	void UnloadAnimationSet(int handle);
	int LoadFontFile(const std::string& path);
	void UnloadFont(int handle);

	// The loaded resource at `handle`, or null for -1, an unknown handle or a freed one.
	[[nodiscard]] const Texture2D* LoadedTexture(int handle) const;
	[[nodiscard]] Model* LoadedModel(int handle);
	[[nodiscard]] const Mesh* LoadedRuntimeMesh(int handle) const;
	[[nodiscard]] const SkeletalSet* LoadedAnimationSet(int handle) const;
	[[nodiscard]] const Font* LoadedFont(int handle) const;

	// ── Lighting (raylib_gpu.cpp) ──

	// Every lit program's camera uniforms.
	void UploadCamera(glm::vec3 position, glm::vec3 forward);
	// The Frame's lighting into every lit program: the sun, the ambient light, the planar shadows and `clusters`, which
	// the caller has built for this Frame.
	void UploadLighting(const RenderLight& sun, const RenderEnvironment& environment);
	// The Frame's clustered point lights; reused across Frames to reuse its buffers.
	LightClusters clusters;

	// ── Drawing (raylib_gpu_draw.cpp) ──

	[[nodiscard]] bool LitReady() const { return lit_.ready; }
	[[nodiscard]] bool SkinnedReady() const { return skin_.ready; }
	[[nodiscard]] bool InstancedReady() const { return inst_.ready; }

	// True when model `handle` is loaded and holds sub-mesh `part`.
	[[nodiscard]] bool HasModelPart(int handle, int part);

	// A unit primitive through the lit program.
	void DrawUnit(UnitMesh mesh, const glm::mat4& model, const DrawMaterial& material);
	void DrawRuntimeMesh(const Mesh& mesh, const glm::mat4& model, const DrawMaterial& material);
	// Sub-mesh `part` of loaded model `handle`, with the model's authored color, texture and double-sided flag under
	// `material`; through the skinned program when `skinned` (the caller has posed the bones).
	void DrawModelPart(int handle, int part, const glm::mat4& transform, const DrawMaterial& material, bool skinned);
	// One instanced draw (plus an optional planar-shadow pass) of a unit primitive, or of sub-mesh `part` of loaded
	// model `handle`, at each of `transforms` with the matching tint in `tints`. Returns the GL draw calls made.
	int DrawUnitInstances(
		UnitMesh mesh,
		const DrawMaterial& material,
		std::span<const glm::mat4> transforms,
		std::span<const core::Rgba> tints
	);
	// Returns -1, having drawn nothing, when the model's parts can't be instanced; the caller then draws them one by one.
	// The caller has checked HasModelPart.
	int DrawModelPartInstances(
		int handle,
		int part,
		const DrawMaterial& material,
		std::span<const glm::mat4> transforms,
		std::span<const core::Rgba> tints
	);

	// The 2D list, with a clip stack for ScrollRect regions. `texture_of` maps an image Asset to its texture handle.
	void DrawCanvas(
		std::span<const ui::UIDrawCommand> commands,
		const AssetCache<int>& fonts,
		const std::function<int(flecs::entity_t)>& texture_of
	) const;

private:
	void InitLitResources();
	void ShutdownLitResources();
	void InitInstancedResources();
	void ShutdownInstancedResources();
	void InitLightClusterTextures();
	void ShutdownLightClusterTextures();
	void UploadLightClusters();
	template<typename Fn>
	void ForEachLitProgram(Fn fn);

	void DrawLitMesh(
		LitState& lit,
		const Mesh& mesh,
		const glm::mat4& model,
		const DrawMaterial& material,
		const Texture2D& fallback_texture
	);
	int DrawInstances(
		RenderMesh& rm,
		const DrawMaterial& material,
		const Texture2D& fallback_texture,
		std::span<const glm::mat4> transforms
	);
	void EnsureInstanceBuffers(RenderMesh& rm, int count);
	std::vector<RenderMesh>& ModelParts(int handle);
	static void UnloadInstanceBuffers(const RenderMesh& rm);
	// Frees what a model's parts own (their VAOs and per-instance buffers); the geometry belongs to the model.
	static void UnloadModelParts(std::vector<RenderMesh>& parts);
	[[nodiscard]] Texture2D TextureOr(int handle, const Texture2D& fallback) const;
	[[nodiscard]] Texture2D MeshFallbackTexture(const Model& model, int i) const;
	[[nodiscard]] DrawMaterial
	WithMeshDoubleSided(const DrawMaterial& material, int handle, const Model& model, int i) const;

	LitState lit_;
	LitState
		skin_; // lit_skinned.vs + lit.fs; `ready` stays false when it fails to load, and skinned models draw in bind pose
	InstancedState inst_;

	std::array<Mesh, kUnitMeshCount> units_{}; // the direct path's unit primitives
	// The batch's unit primitives, dedicated to instancing so their VAO's instance attributes never reach a direct draw.
	std::array<RenderMesh, kUnitMeshCount> instancedUnits_{};

	// The Asset tables, indexed by handle.
	std::vector<Texture2D> textures_; // a freed slot keeps id 0
	std::vector<Model> models_;       // a freed slot keeps meshCount 0
	// Per model handle, the glTF doubleSided flag of each raylib material (index 0 is raylib's default material, always
	// false; index i + 1 is glTF material i). Empty for a model that isn't glTF.
	std::vector<std::vector<bool>> modelDoubleSided_;
	// Per model handle, one RenderMesh per sub-mesh, built on the model's first instanced draw (empty until then). Each
	// is a copy of the model's Mesh that borrows its geometry but has a VAO of its own: the instance attributes would
	// otherwise overwrite attribute slots (vertex colors, tangents, bones) the model's direct and skinned draws read.
	std::vector<std::vector<RenderMesh>> modelParts_;
	std::vector<Mesh> runtimeMeshes_;       // a freed slot keeps vertexCount 0
	std::vector<SkeletalSet> skeletalSets_; // a freed slot keeps clips null
	std::vector<Font> fonts_;               // a freed slot keeps texture id 0

	// The clustered point lights on the GPU, in the layout lighting.glsl reads.
	unsigned int lightTexture_ = 0;
	unsigned int clusterTexture_ = 0;
	unsigned int lightIndexTexture_ = 0;
	std::vector<float> texels_;             // staging buffer, reused across uploads
	std::vector<glm::vec4> instanceColors_; // scratch: one instanced draw's colors
};

} // namespace engine::render
