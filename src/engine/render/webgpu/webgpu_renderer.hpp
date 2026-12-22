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

#include "engine/gfx/gfx.hpp"
#include "engine/render/asset_cache.hpp"
#include "engine/render/light_clusters.hpp"
#include "engine/render/pipeline_warm_up.hpp"
#include "engine/render/render_passes.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/shape_mesh.hpp"
#include "engine/render/skin_regions.hpp"
#include "surface_pipelines.hpp"
#include "webgpu_canvas.hpp"
#include "webgpu_imgui.hpp"
#include "webgpu_meshes.hpp"
#include "webgpu_textures.hpp"

namespace engine::render {

// The Renderer on WebGPU (render phase 2, #149), built with ENGINE_RENDERER=webgpu. Each Frame it draws the first
// view's shapes (cube, sphere, quad, capsule) and mesh parts through the standard surface shader, lit by Phong as the
// raylib build lights them, into RGBA16F color and reversed-Z depth targets of RenderSettings' MSAA sample count. A
// model part draws with its glTF material Asset under its entity's material (part_material.hpp). Meshes and textures are
// uploaded by Asset and version (webgpu_meshes.hpp, webgpu_textures.hpp). Before any view, one compute pass (the
// skinning pass, skinning.wgsl) poses each skinned model whose pose version moved into its region of a pooled buffer
// (skin_regions.hpp), whether it's in view or not, and its parts draw from those posed positions and normals with the
// mesh's own uv0 and color0. A paused model is not posed again, and a Frame with nothing to pose runs no compute pass.
// One render pass draws the opaque items, then the 3D lines (depth-tested and writing depth),
// then the translucent items back to front (testing depth without writing it). The MSAA resolve follows as its own
// step, then the output step copies the resolved color onto the window's surface. The Canvas is letterboxed into the
// window's real pixels (window::FitCanvas): the color and depth targets are the letterbox's size, the output step
// draws into it and leaves black bars around it, and the 2D list draws on top in window pixels, cut to the letterbox
// (webgpu_canvas.hpp). The debug UI draws last, over the whole window. The surface pipelines a
// Frame needs are warmed up ahead of their draws whenever the asset list or the sample count changes
// (pipeline_warm_up.hpp). Construct it after the window's surface exists (window::SdlWindow::AttachGpu); the window
// outlives it. `asset_dir` is the root of the game's assets, whose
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
	// Whether a shader or pipeline of its own steps is still compiling (the output step, the 2D list, the skinning pass),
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
	// What one draw of a unit shape or mesh part draws with and draws, bar its Draw (instances_). Equal ones share an
	// instanced draw call, whatever their materials: each instance reads its own block. `group` is DrawGroupOf's. A mesh
	// part has its mesh Asset in `mesh` (0 for a unit shape, drawn as `shape`). A posed model's part has its model's
	// region of posedBuffer_ in `posed` (vertex_count 0 for none: the mesh's own streams).
	struct SurfaceDraw {
		gfx::SurfacePipelineKey key{};
		uint32_t group{0};
		UnitShape shape{UnitShape::Cube};
		flecs::entity_t mesh{0};
		uint32_t part{0};
		SkinRegion posed{};

		auto operator<=>(const SurfaceDraw&) const = default;
	};
	// One draw, laid out as bindings.wgsl's Draw.
	struct DrawData {
		glm::mat4 model;
		std::array<glm::vec4, 3> normal; // a mat3x3f's columns, each padded to 16 bytes
		uint32_t material;               // the drawMaterials_ index, which is its slot in materialBuffer_
		std::array<uint32_t, 3> spare;
	};
	static_assert(sizeof(DrawData) == 128);
	// drawOrder_[first, first + count): draws that share one instanced draw call.
	struct DrawRun {
		uint32_t first{0};
		uint32_t count{0};
	};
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
	// Remakes the color and depth targets when the surface's size or the sample count changed.
	void ResizeTargets(uint32_t width, uint32_t height, uint32_t samples);
	// Starts the Frame's surface pipelines when its asset list or the sample count moved since the last warm-up.
	void WarmUp(const RenderFrame& frame);
	void WriteFrameUniforms(const RenderFrame& frame, const View& view, uint32_t width, uint32_t height);
	void WriteLights();
	void WriteMaterials(const RenderFrame& frame);
	// The drawMaterials_ index of what `item` draws with: its entity's material, or for a model part with a material
	// Asset, the two merged (MaterialForPart), added once per pair a Frame.
	uint32_t DrawMaterialOf(const RenderFrame& frame, const DrawItem& item);
	// The drawMaterials_ index standing for every material that binds what `material` does (SurfaceDraw::group).
	uint32_t DrawGroupOf(uint32_t material);
	[[nodiscard]] static DrawData InstanceOf(const glm::mat4& model, uint32_t material);
	// Fills drawOrder_ with draws_'s indices, one batch's together, in the order they were collected within it, and
	// runs_ with a run per batch.
	void OrderByBatch();
	void CollectDraws(const RenderFrame& frame, const View& view);
	void WriteLines(const RenderFrame& frame);
	// Draws runs_[first, last), one instanced draw each.
	void DrawSurfaces(const wgpu::RenderPassEncoder& pass, size_t first, size_t last);
	void DrawLines(const wgpu::RenderPassEncoder& pass);
	void BuildOutputPipeline(const std::filesystem::path& shader_dir);
	void BuildLinesShader(const std::filesystem::path& shader_dir);
	// The output step's pipeline, made once its shader compiled; null until then, or when output.wgsl failed.
	[[nodiscard]] const wgpu::RenderPipeline* OutputPipeline();
	// The lines step's pipeline at the targets' sample count; null when lines.wgsl failed.
	[[nodiscard]] const wgpu::RenderPipeline* LinesPipeline();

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

	// Stand-ins: a white texture for a material map that's absent, and the pass group's engine textures.
	wgpu::TextureView white_;
	std::vector<wgpu::Texture> dummies_;

	wgpu::Buffer frameBuffer_;    // group 0: one view
	wgpu::Buffer materialBuffer_; // group 2's material blocks, gfx::kMaterialBlockBytes apart, grown as needed
	wgpu::Buffer drawBuffer_;     // group 3's Draw array, grown as needed
	wgpu::Buffer lightBuffer_;    // the point lights, kMaxVisibleLights of them at most
	wgpu::Buffer clusterBuffer_;  // the cluster ranges, kClusterCount
	wgpu::Buffer indexBuffer_;    // the cluster light indices, kMaxLightsPerCluster a cluster at most
	wgpu::Buffer shadowBuffer_;   // the shadow matrices: none until shadows come
	wgpu::Buffer lineBuffer_;     // the Frame's line vertices, grown as needed
	wgpu::BindGroup frameGroup_;
	wgpu::BindGroup passGroup_;
	wgpu::BindGroup drawGroup_;
	// A material group by what it binds: [0] its shader (0 for one on the standard layout), then each texture it binds
	// in binding order (0 for the white stand-in).
	using MaterialGroupKey = std::array<flecs::entity_t, 1 + gfx::kMaxMaterialTextures>;
	std::map<MaterialGroupKey, wgpu::BindGroup> materialGroups_;
	[[nodiscard]] MaterialGroupKey GroupKeyOf(const RenderMaterial& material);
	[[nodiscard]] const wgpu::BindGroup& MaterialGroup(uint32_t material);
	std::vector<flecs::entity_t> groupTextures_; // scratch: one group's textures

	window::CanvasFit viewport_; // where the Canvas lands in the surface this Frame
	// The Frame's targets, at the Canvas's letterboxed size: the scene pass draws into msaaView_ (samples_ > 1) or colorView_,
	// and the resolve step leaves colorView_ holding one sample a pixel, which the output step reads.
	wgpu::Texture color_;
	wgpu::TextureView colorView_;
	wgpu::TextureView msaaView_;
	wgpu::TextureView depthView_;
	uint32_t width_{0};
	uint32_t height_{0};
	uint32_t samples_{0};
	// What the last warm-up was derived from: the asset list's version and the sample count.
	uint64_t warmedAssets_{0};
	uint32_t warmedSamples_{0};
	// The output step: output.wgsl, drawn from the color target. Without it nothing 3D shows.
	std::unique_ptr<gfx::ShaderBuild> outputShader_;
	std::optional<gfx::PipelineBuild> outputPipeline_;
	wgpu::BindGroupLayout outputLayout_;
	wgpu::PipelineLayout outputPipelineLayout_;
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
	wgpu::ComputePipeline skinningPipeline_;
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
	std::vector<SurfaceDraw> draws_;          // scratch: the Frame's opaque draws, then its translucent ones
	std::map<SurfaceDraw, uint32_t> batches_; // scratch: OrderByBatch's count, then next place, per batch
	std::vector<uint32_t*> drawBatch_;        // scratch: each draw's entry in batches_
	std::vector<uint32_t> drawOrder_;         // scratch: draws_ in drawing order: opaque by batch, then translucent
	std::vector<DrawRun> runs_;               // scratch: the Frame's draw calls, the opaque ones first
	size_t opaqueRuns_{0};                    // how many of runs_ are opaque
	std::vector<DrawData> instances_;         // scratch: each of draws_'s Draw
	std::vector<DrawData> drawData_;          // scratch: group 3's contents, instances_ in drawing order
	std::vector<uint8_t> uniformData_; // scratch: a buffer's contents before it is written
	std::vector<uint32_t> indexData_;  // scratch: the cluster light indices widened to u32
	std::vector<LineVertex> lineData_; // scratch: the Frame's line vertices, two a line
};

} // namespace engine::render
