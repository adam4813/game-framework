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
#include "engine/render/render_passes.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/shape_mesh.hpp"
#include "surface_pipelines.hpp"
#include "webgpu_imgui.hpp"
#include "webgpu_textures.hpp"

namespace engine::render {

// The Renderer on WebGPU (render phase 2, #149), built with ENGINE_RENDERER=webgpu. Each Frame it draws the first
// view's opaque shapes (cube, sphere, quad, capsule) through the standard surface shader, lit by Phong as the raylib
// build lights them, into an RGBA16F target with reversed-Z depth; the output step copies that onto the window's
// surface, and the debug UI draws on top. Meshes, lines, translucent items and the 2D list come in later changes. It
// draws at the window's size: there is no Canvas texture yet. Construct it after the window's surface exists
// (window::SdlWindow::AttachGpu); the window outlives it. `asset_dir` is the root of the game's assets, whose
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
	// A unit shape's vertex streams (the rigid layout) and indices.
	struct ShapeBuffers {
		std::array<wgpu::Buffer, gfx::kVertexStreamCount> streams;
		wgpu::Buffer indices;
		uint32_t index_count{0};
	};
	// One opaque draw of one unit shape, before it is grouped into instanced draws.
	struct OpaqueDraw {
		gfx::ShaderVariant variant{};
		gfx::SurfaceRaster raster{};
		uint32_t material{0};
		UnitShape shape{UnitShape::Cube};
		glm::mat4 model{1.0F};
	};

	void SyncAssets(const RenderFrame& frame);
	void ResizeTargets(uint32_t width, uint32_t height);
	void WriteFrameUniforms(const RenderFrame& frame, const View& view, uint32_t width, uint32_t height);
	void WriteLights();
	void WriteMaterials(const RenderFrame& frame);
	void CollectOpaqueDraws(const RenderFrame& frame, const View& view);
	void DrawOpaque(const wgpu::RenderPassEncoder& pass, const RenderFrame& frame);
	[[nodiscard]] const wgpu::BindGroup& MaterialGroup(const RenderFrame& frame, uint32_t material);
	void BuildOutputPipeline(const std::filesystem::path& shader_dir);
	// The output step's pipeline, made once its shader compiled; null until then, or when output.wgsl failed.
	[[nodiscard]] const wgpu::RenderPipeline* OutputPipeline();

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
	wgpu::BindGroup frameGroup_;
	wgpu::BindGroup passGroup_;
	wgpu::BindGroup drawGroup_;
	std::map<flecs::entity_t, wgpu::BindGroup> materialGroups_; // by albedo texture (0 for none)

	// The Frame's color and depth targets, at the surface's size.
	wgpu::Texture color_;
	wgpu::TextureView colorView_;
	wgpu::TextureView depthView_;
	uint32_t width_{0};
	uint32_t height_{0};
	// The output step: output.wgsl, drawn from the color target. Without it nothing 3D shows.
	std::unique_ptr<gfx::ShaderBuild> outputShader_;
	std::optional<gfx::PipelineBuild> outputPipeline_;
	wgpu::BindGroupLayout outputLayout_;
	wgpu::PipelineLayout outputPipelineLayout_;
	wgpu::BindGroup outputGroup_;

	LightClusters clusters_;
	LightBudgetWarnings warnedLights_;
	DrawPasses passes_;
	std::vector<OpaqueDraw> draws_;     // scratch: the Frame's opaque draws, sorted
	std::vector<glm::mat4> drawData_;   // scratch: group 3's contents, model and normal matrix per draw
	std::vector<uint8_t> uniformData_;  // scratch: a buffer's contents before it is written
	std::vector<uint32_t> indexData_;   // scratch: the cluster light indices widened to u32
};

} // namespace engine::render
