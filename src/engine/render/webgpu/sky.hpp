#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/render_frame.hpp"

namespace engine::render {

// Draws the environment behind the scene (Environment::draw_background), with sky.wgsl.
class Sky {
public:
	// `cube` is the environment, the same texture for good.
	Sky(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir, const wgpu::Texture& cube);

	// The pipeline to Draw with on targets of `samples` samples a pixel, which the device may yet refuse. Null when the
	// shader is still compiling or either failed.
	[[nodiscard]] const gfx::PipelineBuild* Pipeline(uint32_t samples);
	// Draws it as `view` sees it, into a pass on the scene's targets, wherever nothing has been drawn.
	void
	Draw(const wgpu::RenderPassEncoder& pass, const wgpu::RenderPipeline& pipeline, const View& view, float intensity);

private:
	gfx::Gpu gpu_;
	std::unique_ptr<gfx::ShaderBuild> shader_;
	wgpu::PipelineLayout layout_;
	wgpu::Buffer uniforms_;
	wgpu::BindGroup group_;
	std::map<uint32_t, gfx::PipelineBuild> pipelines_; // by sample count
};

} // namespace engine::render
