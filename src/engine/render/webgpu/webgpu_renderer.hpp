#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/asset_cache.hpp"
#include "engine/render/light_clusters.hpp"
#include "engine/render/pipeline_warm_up.hpp"
#include "engine/render/render_passes.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/shape_mesh.hpp"
#include "surface_pipelines.hpp"
#include "webgpu_imgui.hpp"
#include "webgpu_meshes.hpp"
#include "webgpu_textures.hpp"

namespace engine::render {

// The Renderer on WebGPU (render phase 2, #149), built with ENGINE_RENDERER=webgpu. Each Frame it draws the first
// view's shapes (cube, sphere, quad, capsule) and mesh parts through the standard surface shader, lit by Phong as the
// raylib build lights them, into RGBA16F color and reversed-Z depth targets of RenderSettings' MSAA sample count. A
// model part draws with its glTF material Asset under its entity's material (part_material.hpp); a skinned one stands
// in its bind pose until skinning comes. Meshes and textures are uploaded by Asset and version (webgpu_meshes.hpp,
// webgpu_textures.hpp). One render pass draws the opaque items, then the 3D lines (depth-tested and writing depth),
// then the translucent items back to front (testing depth without writing it). The MSAA resolve follows as its own
// step, then the output step copies the resolved color onto the window's surface and the debug UI draws on top. The 2D
// list comes in a later change. It draws at the window's size: there is no Canvas texture yet. The surface pipelines a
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
	// One draw of one unit shape or mesh part, before runs of them are grouped into instanced draws. `material` indexes
	// drawMaterials_. A mesh part has its mesh Asset in `mesh` (0 for a unit shape, drawn as `shape`).
	struct SurfaceDraw {
		gfx::SurfacePipelineKey key{};
		uint32_t material{0};
		UnitShape shape{UnitShape::Cube};
		flecs::entity_t mesh{0};
		uint32_t part{0};
		glm::mat4 model{1.0F};

		// Whether `other` draws the same geometry with the same pipeline and material, so the two share a draw call.
		[[nodiscard]] bool SharesDrawWith(const SurfaceDraw& other) const {
			return key == other.key
				   && material == other.material
				   && shape == other.shape
				   && mesh == other.mesh
				   && part == other.part;
		}
	};

	void SyncAssets(const RenderFrame& frame);
	// Remakes the color and depth targets when the surface's size or the sample count changed.
	void ResizeTargets(uint32_t width, uint32_t height, uint32_t samples);
	// Starts the Frame's surface pipelines when its asset list or the sample count moved since the last warm-up.
	void WarmUp(const RenderFrame& frame);
	void WriteFrameUniforms(const RenderFrame& frame, const View& view, uint32_t width, uint32_t height);
	void WriteLights();
	void WriteMaterials();
	// The drawMaterials_ index of what `item` draws with: its entity's material, or for a model part with a material
	// Asset, the two merged (MaterialForPart), added once per pair a Frame.
	uint32_t DrawMaterialOf(const RenderFrame& frame, const DrawItem& item);
	void CollectDraws(const RenderFrame& frame, const View& view);
	void WriteLines(const RenderFrame& frame);
	// Draws draws_[first, last): runs of one pipeline, material and shape as one instanced draw each.
	void DrawSurfaces(const wgpu::RenderPassEncoder& pass, size_t first, size_t last);
	void DrawLines(const wgpu::RenderPassEncoder& pass);
	[[nodiscard]] const wgpu::BindGroup& MaterialGroup(uint32_t material);
	void BuildOutputPipeline(const std::filesystem::path& shader_dir);
	void BuildLinesShader(const std::filesystem::path& shader_dir);
	// The output step's pipeline, made once its shader compiled; null until then, or when output.wgsl failed.
	[[nodiscard]] const wgpu::RenderPipeline* OutputPipeline();
	// The lines step's pipeline at the targets' sample count; null when lines.wgsl failed.
	[[nodiscard]] const wgpu::RenderPipeline* LinesPipeline();

	gfx::Gpu gpu_;
	gfx::Surface& surface_;
#ifdef ENGINE_DEBUG_UI
	WebGpuImGui debug_ui_;
#endif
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
	wgpu::Buffer materialBuffer_; // group 2's uniform blocks, gfx::kUniformStride apart, grown as needed
	wgpu::Buffer drawBuffer_;     // group 3's Draw array, grown as needed
	wgpu::Buffer lightBuffer_;    // the point lights, kMaxVisibleLights of them at most
	wgpu::Buffer clusterBuffer_;  // the cluster ranges, kClusterCount
	wgpu::Buffer indexBuffer_;    // the cluster light indices, kMaxLightsPerCluster a cluster at most
	wgpu::Buffer shadowBuffer_;   // the shadow matrices: none until shadows come
	wgpu::Buffer lineBuffer_;     // the Frame's line vertices, grown as needed
	wgpu::BindGroup frameGroup_;
	wgpu::BindGroup passGroup_;
	wgpu::BindGroup drawGroup_;
	std::map<flecs::entity_t, wgpu::BindGroup> materialGroups_; // by albedo texture (0 for none)

	// The Frame's targets, at the surface's size: the scene pass draws into msaaView_ (samples_ > 1) or colorView_,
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

	LightClusters clusters_;
	LightBudgetWarnings warnedLights_;
	DrawPasses passes_;
	// scratch: the materials the Frame's draws use, the frame's own first, then each (entity, part) pair's merge
	std::vector<RenderMaterial> drawMaterials_;
	std::map<std::pair<uint32_t, uint32_t>, uint32_t> mergedMaterials_; // scratch: (material, part_material) -> index
	std::vector<SurfaceDraw> draws_;   // scratch: the Frame's opaque draws, grouped, then its translucent ones in order
	size_t opaqueDraws_{0};            // how many of draws_ are opaque
	std::vector<glm::mat4> drawData_;  // scratch: group 3's contents, model and normal matrix per draw
	std::vector<uint8_t> uniformData_; // scratch: a buffer's contents before it is written
	std::vector<uint32_t> indexData_;  // scratch: the cluster light indices widened to u32
	std::vector<LineVertex> lineData_; // scratch: the Frame's line vertices, two a line
};

} // namespace engine::render
