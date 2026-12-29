#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "engine/assets/assets_components.hpp"
#include "engine/gfx/gfx.hpp"
#include "engine/render/environment_image.hpp"
#include "engine/render/render_frame.hpp"

namespace engine::render {

// What surfaces reflect of the Environment: a cube map whose mips are blurred for rougher and rougher surfaces, from 0 in
// the first to 1 in the last. environment.wgsl fills it on the GPU, a render pass per face and mip, only when the environment's
// version isn't the one it holds. Also what they scatter of it (Diffuse), worked out on the CPU just as rarely.
class EnvironmentFilter {
public:
	EnvironmentFilter(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir);
	EnvironmentFilter(const EnvironmentFilter&) = delete; // its steps point at its pipelines
	EnvironmentFilter& operator=(const EnvironmentFilter&) = delete;

	// The cube to bind, the same one for good. Black until the first pass.
	[[nodiscard]] const wgpu::Texture& Cube() const { return cube_; }
	// Takes in `environment` and `image`, its image Asset's data (null for none), before Diffuse and Encode. An image
	// without `light` leaves the gradient. Uploads an image it hasn't seen.
	void Sync(const RenderEnvironment& environment, const assets::ImageData* image);
	// The diffuse light of the environment last synced, at intensity 1.
	[[nodiscard]] const DiffuseSh& Diffuse() const { return diffuse_; }
	// Whether environment.wgsl or its pipelines are still being made. Polls them without waiting.
	[[nodiscard]] bool Compiling() { return Poll() == gfx::BuildState::Pending; }
	// Whether the cube holds an environment at all.
	[[nodiscard]] bool Filled() const { return version_.has_value(); }
	// Whether the cube holds `environment`.
	[[nodiscard]] bool Holds(const RenderEnvironment& environment) const { return version_ == environment.version; }
	// Records the passes when the cube doesn't hold `environment` and the pipelines are ready. True when it did.
	bool Encode(const RenderEnvironment& environment, const wgpu::CommandEncoder& encoder, gfx::GpuTimer& timer);
	// The passes last recorded may never run, so the next Encode records them again.
	void Discard() { version_.reset(); }

private:
	void MakePipelines();
	// Failed when any of it did.
	gfx::BuildState Poll();
	// Draws one mip of the source or the cube, all six faces.
	struct Step {
		const gfx::PipelineBuild* pipeline;
		wgpu::BindGroup group;
		std::array<wgpu::TextureView, 6> faces;
		uint32_t size; // the mip's side in texels
		float roughness{0.0F};
	};
	void AddStep(
		const gfx::PipelineBuild& pipeline,
		const wgpu::TextureView& read,
		const wgpu::Texture& written,
		uint32_t mip,
		float roughness
	);
	[[nodiscard]] wgpu::BindGroup MakeGroup(size_t step, const wgpu::TextureView& read) const;
	void UploadImage(const assets::ImageData& image);

	gfx::Gpu gpu_;
	std::unique_ptr<gfx::ShaderBuild> shader_;
	bool started_{false}; // the pipelines are made, which waits for the shader
	wgpu::BindGroupLayout groupLayout_;
	wgpu::PipelineLayout layout_;
	gfx::PipelineBuild sourcePipeline_;
	gfx::PipelineBuild downsamplePipeline_;
	gfx::PipelineBuild filterPipeline_;
	wgpu::Sampler sampler_;
	wgpu::Buffer params_;  // a block per step
	wgpu::Texture source_; // the environment unblurred, with plain averaged mips
	wgpu::Texture cube_;
	wgpu::TextureView imageView_; // the image, or one texel nothing reads
	LightImage smallImage_;       // the image, small enough to sum; empty for the gradient
	flecs::entity_t image_{0};    // what the two hold, and its version
	uint32_t imageVersion_{0};
	DiffuseSh diffuse_{};
	std::optional<uint32_t> diffuseVersion_; // of the environment diffuse_ is of
	std::vector<Step> steps_;         // in order
	std::optional<uint32_t> version_; // of the environment cube_ holds
};

} // namespace engine::render
