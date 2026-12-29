#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/render_frame.hpp"

namespace engine::render {

// What surfaces reflect of the Environment: a cube map whose mips are blurred for rougher and rougher surfaces, from 0 in
// the first to 1 in the last. environment.wgsl fills it on the GPU, a render pass per face and mip, only when the environment's
// version isn't the one it holds.
class EnvironmentFilter {
public:
	EnvironmentFilter(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir);
	EnvironmentFilter(const EnvironmentFilter&) = delete; // its steps point at its pipelines
	EnvironmentFilter& operator=(const EnvironmentFilter&) = delete;

	// The cube to bind, the same one for good. Black until the first pass.
	[[nodiscard]] const wgpu::Texture& Cube() const { return cube_; }
	// Whether environment.wgsl is still compiling. Polls it without waiting.
	[[nodiscard]] bool Compiling();
	// Whether the cube holds `environment`.
	[[nodiscard]] bool Holds(const RenderEnvironment& environment) const { return version_ == environment.version; }
	// Records the passes when the cube doesn't hold `environment` and the shader is ready. True when it did.
	bool Encode(const RenderEnvironment& environment, const wgpu::CommandEncoder& encoder, gfx::GpuTimer& timer);

private:
	// Draws one mip of the source or the cube, all six faces.
	struct Step {
		const wgpu::RenderPipeline* pipeline;
		wgpu::BindGroup group;
		std::array<wgpu::TextureView, 6> faces;
		uint32_t size; // the mip's side in texels
		float roughness{0.0F};
	};
	void AddStep(
		const wgpu::RenderPipeline& pipeline,
		const wgpu::TextureView& read,
		const wgpu::Texture& written,
		uint32_t mip,
		float roughness
	);

	gfx::Gpu gpu_;
	std::unique_ptr<gfx::ShaderBuild> shader_;
	bool ready_{false}; // the pipelines exist
	wgpu::BindGroupLayout groupLayout_;
	wgpu::PipelineLayout layout_;
	wgpu::RenderPipeline sourcePipeline_;
	wgpu::RenderPipeline downsamplePipeline_;
	wgpu::RenderPipeline filterPipeline_;
	wgpu::Sampler sampler_;
	wgpu::Buffer params_;  // a block per step
	wgpu::Texture source_; // the environment unblurred, with plain averaged mips
	wgpu::Texture cube_;
	std::vector<Step> steps_;         // in order
	std::optional<uint32_t> version_; // of the environment cube_ holds
};

} // namespace engine::render
