#pragma once

#include <array>
#include <compare>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "bloom.hpp"
#include "engine/gfx/gfx.hpp"
#include "engine/render/asset_cache.hpp"
#include "engine/render/draw_batches.hpp"
#include "engine/render/draw_tracker.hpp"
#include "engine/render/light_clusters.hpp"
#include "engine/render/pipeline_warm_up.hpp"
#include "engine/render/render_passes.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/shadow_atlas.hpp"
#include "engine/render/shadow_tile_cache.hpp"
#include "engine/render/shadow_views.hpp"
#include "engine/render/shape_mesh.hpp"
#include "engine/render/skin_regions.hpp"
#include "environment_filter.hpp"
#include "shadow_atlas_view.hpp"
#include "shadow_clear.hpp"
#include "sky.hpp"
#include "surface_pipelines.hpp"
#include "webgpu_canvas.hpp"
#include "webgpu_imgui.hpp"
#include "webgpu_meshes.hpp"
#include "webgpu_textures.hpp"

namespace engine::render {

// The Renderer on WebGPU (render phase 2, #149; ADR 0011). Each Frame it draws the first
// view's shapes (cube, sphere, quad, capsule) and mesh parts through the standard surface shader, lit by
// lighting.wgsl, into RGBA16F color and reversed-Z depth targets of RenderSettings' MSAA sample count. A
// model part draws with its glTF material Asset under its entity's material (part_material.hpp). Meshes and textures are
// uploaded by Asset and version (webgpu_meshes.hpp, webgpu_textures.hpp). Before any view, one compute pass (the
// skinning pass, skinning.wgsl) poses each skinned model whose pose version moved into its region of a pooled buffer
// (skin_regions.hpp), whether it's in view or not, and its parts draw from those posed positions and normals with the
// mesh's own uv0 and color0. A paused model is not posed again, and a Frame with nothing to pose runs no compute pass.
// The environment surfaces reflect is filtered ahead of the views too, only when it changed (environment_filter.hpp).
// The main directional light's shadow views (shadow_views.hpp) each draw their casters, depth only, into a layer of the
// cascade array, and the point and spot lights' (shadow_atlas.hpp) into tiles of the shadow atlas, kept
// until something in them changes (shadow_tile_cache.hpp). With
// RenderSettings' depth prepass, the opaque items' depth is drawn next, on its own, and shading then keeps only what
// is at that depth. One render pass draws the opaque items, then the 3D lines (depth-tested and writing depth), then
// the translucent items back to front (testing depth without writing it). Color is linear light. Bloom (bloom.hpp),
// when the level has any, blurs a resolved copy of it down and up a mip chain. The output step mixes that in, then
// exposes and tone-maps it, each MSAA sample before they are averaged, onto the window's surface (tone_curve.hpp);
// unlit colors, 3D lines and the clear color are drawn as the inverse, so at bloom 0 they come out as authored. The
// Canvas is letterboxed into the window's real pixels (window::FitCanvas): the color and depth targets are the
// letterbox's size, the output step draws into it and leaves black bars around it, and the 2D list draws on top in
// window pixels, cut to the letterbox (webgpu_canvas.hpp). The debug UI draws last, over the whole window. The
// surface pipelines a Frame needs are warmed up ahead of their draws whenever the asset list, the sample count, the
// depth prepass or whether any light casts changes (pipeline_warm_up.hpp). Construct it after the window's surface
// exists (window::SdlWindow::AttachGpu); the window outlives it. `asset_dir` is the root of the game's assets, whose
// shaders/wgsl/ holds the engine's WGSL.
class WebGpuRenderer final : public Renderer {
public:
	WebGpuRenderer(gfx::Gpu gpu, gfx::Surface& surface, const std::filesystem::path& asset_dir);
	~WebGpuRenderer() override;
	WebGpuRenderer(const WebGpuRenderer&) = delete;
	WebGpuRenderer& operator=(const WebGpuRenderer&) = delete;

	void Render(const RenderFrame& frame) override;
	[[nodiscard]] const RenderStats& Stats() const override { return stats_; }
	// Once: the device's loss lands a Frame later on the web, and the drill mustn't count a second.
	bool ForceDeviceLoss() override;

	// Why its GPU device was lost, or null while it works. A lost device draws nothing and can't come back: the caller
	// makes a new Renderer on a new one (RecoveringRenderer).
	[[nodiscard]] std::optional<std::string> DeviceLost() const { return gfx::DeviceLostReason(gpu_); }
	// Whether a shader or pipeline of its own steps is still compiling (the output step, the 2D list, the skinning pass,
	// the environment filter, bloom),
	// so a Frame drawn now would leave that part out. Polls them without waiting, starting the pipelines whose shader
	// compiled. False once all are ready or failed. Surface pipelines don't count: they never skip a draw.
	[[nodiscard]] bool Compiling();

private:
	// One end of a 3D line, laid out as lines.wgsl's LineVertex: position (float32x3), color (unorm8x4).
	struct LineVertex {
		glm::vec3 position;
		core::Rgba color;
	};
	// A unit shape's vertex streams (the rigid layout) and indices.
	struct ShapeBuffers {
		std::array<wgpu::Buffer, gfx::kVertexStreamCount> streams;
		wgpu::Buffer indices;
		uint32_t index_count{0};
	};
	// One draw, laid out as bindings.wgsl's Draw.
	struct DrawData {
		glm::mat4 model;
		std::array<glm::vec4, 3> normal; // a mat3x3f's columns, each padded to 16 bytes
		uint32_t material;               // the drawMaterials_ index, which is its slot in materialBuffer_
		std::array<uint32_t, 3> spare;
	};
	static_assert(sizeof(DrawData) == 128);
	// Where the skinning pass stands this Frame. Ready: the posed regions hold this Frame's poses. Pending: its shader
	// is still compiling (a browser's a Frame or more later), so posed parts are left out and counted as skipped.
	// Failed: skinning.wgsl didn't compile (logged), so posed parts draw in their bind pose.
	enum class SkinningState : uint8_t { Ready, Pending, Failed };

	void SyncAssets(const RenderFrame& frame);
	void BuildSkinning(const std::filesystem::path& shader_dir);
	// Moves skinning_ on: makes the skinning pass's pipeline once its shader compiled.
	void UpdateSkinningState();
	// Works out which models the skinning pass poses this Frame (skinJobs_) and writes what it reads: the Frame's joint
	// matrices and a Skin block per model. Grows the posed-vertex pool when its regions outgrow it.
	void PrepareSkins(const RenderFrame& frame);
	// Records the skinning pass: one dispatch per model in skinJobs_. Nothing when there is none.
	void EncodeSkinning(const RenderFrame& frame, const wgpu::CommandEncoder& encoder);
	// The skinning pass's bind group for mesh Asset `mesh`: its bind-pose streams and skin, the palette, the pool.
	[[nodiscard]] const wgpu::BindGroup& SkinGroup(flecs::entity_t mesh, const GpuMesh& gpu_mesh);
	// The region `item`'s model is posed into this Frame, or none (vertex_count 0): not skinned, not posed, or a Frame
	// whose skinning pass failed.
	[[nodiscard]] SkinRegion PosedRegionOf(const RenderFrame& frame, const DrawItem& item) const;
	// Remakes the color and depth targets when the surface's size, the sample count or `prepass` changed: with a
	// prepass, shaders can read the depth.
	void ResizeTargets(uint32_t width, uint32_t height, uint32_t samples, bool prepass);
	// Starts the Frame's surface pipelines when its asset list, the sample count, whether any light casts or the depth
	// prepass moved since the last warm-up.
	void WarmUp(const RenderFrame& frame);
	// Writes group 0's blocks: `view`'s in slot 0, then each of shadowViews_, the same but for its matrix, so
	// vertex_offset moves a caster in its shadow map as it does on screen.
	void WriteViews(const RenderFrame& frame, const View& view, const RenderLight& sun);
	// Works out the Frame's shadowViews_, makes the cascade array and the atlas fit them, and writes their lookup
	// matrices. Neither texture is made before a light needs it.
	void PrepareShadowMaps(const RenderFrame& frame, const View& view, const RenderLight& sun);
	// Works out staleTiles_, the tiles whose map changed since they were drawn.
	void FindStaleTiles(const RenderFrame& frame);
	void EncodeShadowMaps(const wgpu::CommandEncoder& encoder);
	// Draws staleTiles_ in one pass over the atlas, which keeps the others. No pass when there are none.
	void EncodeShadowAtlas(const wgpu::CommandEncoder& encoder);
	// Draws the opaque runs' depth into the scene's depth target, which the scene's pass then only tests.
	void EncodeDepthPrepass(const wgpu::CommandEncoder& encoder);
	void WriteLights();
	void WriteMaterials(const RenderFrame& frame);
	// The drawMaterials_ index of what `item` draws with: its entity's material, or for a model part with a material
	// Asset, the two merged (MaterialForPart), added once per pair a Frame.
	uint32_t DrawMaterialOf(const RenderFrame& frame, const DrawItem& item);
	// The drawMaterials_ index standing for every material that binds what `material` does (SurfaceDraw::group).
	uint32_t DrawGroupOf(uint32_t material);
	[[nodiscard]] static DrawData InstanceOf(const glm::mat4& model, uint32_t material);
	// Adds the draws of frame.draws[index] to draws_: the scene's, or depth-only ones into a shadow map.
	void CollectItem(const RenderFrame& frame, uint32_t index, bool shadow_caster);
	// Batches what `view` and then each cascade and stale tile draws into runs_, and writes group 3.
	void CollectDraws(const RenderFrame& frame, const View& view);
	void WriteLines(const RenderFrame& frame);
	// Draws runs_[first, last), one instanced draw each, seen from the view in group 0's `slot`: with `prepass`, opaque
	// ones, their depth alone.
	void DrawSurfaces(
		const wgpu::RenderPassEncoder& pass,
		size_t first,
		size_t last,
		uint32_t slot,
		const wgpu::BindGroup& pass_group,
		bool prepass = false
	);
	void DrawSky(const wgpu::RenderPassEncoder& pass, const View& view, const RenderEnvironment& environment);
	void DrawLines(const wgpu::RenderPassEncoder& pass);
	void BuildOutputPipeline(const std::filesystem::path& shader_dir);
	void BuildLinesShader(const std::filesystem::path& shader_dir);
	// The output step for a color target of one sample a pixel, or of several.
	struct OutputStep {
		wgpu::BindGroupLayout group_layout;
		wgpu::PipelineLayout layout;
		std::optional<gfx::PipelineBuild> pipeline;
	};
	// Moves `step`'s pipeline on: starts it once output.wgsl compiled. Failed when either fails.
	gfx::BuildState PollOutput(OutputStep& step);
	// The step for the targets' sample count.
	[[nodiscard]] OutputStep& CurrentOutput() { return samples_ > 1 ? msaaOutput_ : singleOutput_; }
	// The lines step's pipeline at the targets' sample count; null when lines.wgsl failed.
	[[nodiscard]] const gfx::PipelineBuild* LinesPipeline();
	// `build`'s pipeline, to draw with this Frame. The steps that wait until theirs is Ready don't need it.
	const wgpu::RenderPipeline& Use(const gfx::PipelineBuild& build);

	gfx::Gpu gpu_;
	gfx::Surface& surface_;
	bool lostOnPurpose_{false}; // ForceDeviceLoss ran
#ifdef ENGINE_DEBUG_UI
	WebGpuImGui debug_ui_;
#endif
	WebGpuCanvas canvas_;
	gfx::GpuTimer timer_; // GPU time per pass, into stats_.gpu_passes
	RenderStats stats_;

	gfx::SurfaceLayouts layouts_;
	std::unique_ptr<SurfacePipelines> pipelines_;
	TextureSamplers samplers_;
	AssetCache<GpuTexture> textures_;
	AssetCache<GpuMesh> meshes_;
	std::array<ShapeBuffers, kUnitShapeCount> shapes_;

	// Stand-ins: a white texture for a material map that's absent, a flat one for a normal map, and the pass group's
	// engine textures.
	wgpu::TextureView white_;
	wgpu::TextureView flatNormal_;
	std::vector<wgpu::Texture> dummies_;
	EnvironmentFilter environment_; // what surfaces reflect and scatter of the environment
	Sky sky_;
	Bloom bloom_;

	wgpu::Buffer frameBuffer_;    // group 0: a block per view, kViewStride apart, grown as needed
	wgpu::Buffer materialBuffer_; // group 2's material blocks, gfx::kMaterialBlockBytes apart, grown as needed
	wgpu::Buffer drawBuffer_;     // group 3's Draw array, grown as needed
	wgpu::Buffer lightBuffer_;    // the point and spot lights, kMaxVisibleLights of them at most
	wgpu::Buffer clusterBuffer_;  // the cluster ranges, kClusterCount
	wgpu::Buffer indexBuffer_;    // the cluster light indices, kMaxLightsPerCluster a cluster at most
	wgpu::Buffer shadowBuffer_;   // the shadow matrices, one for each of shadowViews_, grown as needed
	wgpu::Buffer lineBuffer_;     // the Frame's line vertices, grown as needed
	wgpu::BindGroup frameGroup_;
	std::vector<wgpu::BindGroupEntry> passEntries_; // passGroup_'s, by binding
	wgpu::BindGroup passGroup_;
	wgpu::BindGroup depthPassGroup_; // all stand-ins, for a pass that draws the shadow maps passGroup_ reads
	std::vector<wgpu::TextureView> shadowLayers_; // the cascade array's layers, to draw into
	uint32_t shadowMapSize_{0};
	wgpu::TextureView shadowAtlas_; // null until a point or spot light casts
	uint32_t shadowAtlasSize_{0};
	ShadowClear shadowClear_;
#ifdef ENGINE_DEBUG_UI
	ShadowAtlasView atlasView_;
#endif
	wgpu::BindGroup drawGroup_;
	// A material group by what it binds: [0] its shader (0 for one on the standard layout), then each texture it binds
	// in binding order (0 for a stand-in).
	using MaterialGroupKey = std::array<flecs::entity_t, 1 + gfx::kMaxMaterialTextures>;
	std::map<MaterialGroupKey, wgpu::BindGroup> materialGroups_;
	[[nodiscard]] MaterialGroupKey GroupKeyOf(const RenderMaterial& material);
	[[nodiscard]] const wgpu::BindGroup& MaterialGroup(uint32_t material);
	std::vector<flecs::entity_t> groupTextures_; // scratch: one group's textures

	window::CanvasFit viewport_; // where the Canvas lands in the surface this Frame
	// The Frame's targets, at the Canvas's letterboxed size, with samples_ samples a pixel: the scene pass draws into
	// them, and the output step reads the color one.
	wgpu::TextureView colorView_;
	wgpu::TextureView depthView_;
	uint32_t width_{0};
	uint32_t height_{0};
	uint32_t samples_{0};
	bool depthReadable_{false}; // the depth target was made for a prepass
	// What the last warm-up was derived from: the asset list's version, the sample count, whether any light casts and the
	// depth prepass.
	uint64_t warmedAssets_{0};
	uint32_t warmedSamples_{0};
	bool warmedShadows_{false};
	bool warmedPrepass_{false};
	// The output step: output.wgsl, drawn from the color target. Without it nothing 3D shows.
	std::unique_ptr<gfx::ShaderBuild> outputShader_;
	OutputStep singleOutput_;
	OutputStep msaaOutput_;
	wgpu::Buffer outputBuffer_; // output.wgsl's Output
	wgpu::BindGroup outputGroup_;
	// The 3D lines step: lines.wgsl, a pipeline per sample count.
	std::unique_ptr<gfx::ShaderBuild> linesShader_;
	wgpu::PipelineLayout linesLayout_;
	std::map<uint32_t, gfx::PipelineBuild> linesPipelines_;
	uint32_t lineVertices_{0};
	// The skinning pass: skinning.wgsl, its own layout (one group), and what it reads and writes.
	std::unique_ptr<gfx::ShaderBuild> skinningShader_;
	wgpu::BindGroupLayout skinningLayout_;
	wgpu::PipelineLayout skinningPipelineLayout_;
	std::optional<gfx::PipelineBuild> skinningPipeline_;
	SkinningState skinning_{SkinningState::Pending};
	SkinRegions skinRegions_;
	std::vector<SkinJob> skinJobs_; // scratch: the models posed this Frame
	wgpu::Buffer posedBuffer_;      // the posed-vertex pool: 24 bytes a vertex, a region per posed model
	wgpu::Buffer paletteBuffer_;    // the Frame's joint matrices, grown as needed
	wgpu::Buffer skinParamsBuffer_; // a Skin block per job, gfx::kUniformStride apart, grown as needed
	std::map<flecs::entity_t, wgpu::BindGroup> skinGroups_; // by mesh Asset; cleared when a buffer they hold moves

	LightClusters clusters_;
	LightBudgetWarnings warnedLights_;
	DrawPasses passes_;
	// scratch: the materials the Frame's draws use, the frame's own first, then each (entity, part) pair's merge
	std::vector<RenderMaterial> drawMaterials_;
	std::map<std::pair<uint32_t, uint32_t>, uint32_t> mergedMaterials_; // scratch: (material, part_material) -> index
	std::map<MaterialGroupKey, uint32_t> firstOfGroup_; // scratch: what a material binds -> DrawGroupOf's index
	std::vector<uint32_t> drawGroups_;        // scratch: DrawGroupOf per drawMaterials_ entry, kNoGroup until asked for
	std::map<flecs::entity_t, uint32_t> casterGroups_; // scratch: a material group with each shader's layout
	ShadowAtlas atlas_;                                // which light has which tile, from Frame to Frame
	std::vector<LocalShadow> localShadows_;            // the Frame's tiles
	std::vector<ShadowView> shadowViews_;              // the Frame's shadow maps: the sun's, then localShadows_'
	uint32_t cascades_{0};                             // how many of them are the sun's
	DrawTracker tracker_;
	ShadowTileCache tileCache_;
	std::vector<uint32_t> staleTiles_;    // the indices in localShadows_ to draw this Frame
	std::vector<bool> tileWhole_;         // scratch: whether none of the draws of each of staleTiles_ was skipped
	bool pipelinesSettled_{true};         // no draw this Frame used a pipeline the device may yet refuse
	std::vector<ShadowView> casterViews_; // scratch: the shadow views to draw, the cascades then staleTiles_'
	std::vector<std::vector<uint32_t>> casters_; // scratch: each of casterViews_' draws
	std::vector<SurfaceDraw> draws_;      // scratch: the Frame's opaque draws, its translucent ones, each caster view's
	std::vector<uint32_t> drawInstances_; // scratch: each of draws_'s index in instances_
	std::vector<uint32_t> itemInstances_; // scratch: each DrawItem's first index in instances_, once a view drew it
	std::vector<DrawData> instances_;     // scratch: the Draws, shared by the views that draw an item
	DrawBatcher batcher_;                 // scratch
	std::vector<uint32_t> drawOrder_;     // scratch: draws_ in drawing order: by batch, the translucent by depth
	std::vector<DrawRun> runs_;           // scratch: the Frame's draw calls, in draws_'s order of kinds
	size_t opaqueRuns_{0};                // where the opaque ones end in runs_
	std::vector<size_t> shadowRuns_;      // where the translucent ones end, then each of casterViews_'
	std::vector<DrawData> drawData_;      // scratch: group 3's contents, instances_ in drawing order
	std::vector<uint8_t> uniformData_; // scratch: a buffer's contents before it is written
	std::vector<uint32_t> indexData_;  // scratch: the cluster light indices widened to u32
	std::vector<LineVertex> lineData_; // scratch: the Frame's line vertices, two a line
};

} // namespace engine::render
