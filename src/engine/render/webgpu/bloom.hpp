#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/bloom_chain.hpp"

namespace engine::render {

// The scene's light, blurred for the output step to mix in (PostProcess::bloom), with bloom.wgsl. A Frame with bloom:
// Prepare, the scene's pass (resolving into ResolveTarget), Encode, then the output step with Group. A Frame without:
// Release, and Group is a stand-in.
class Bloom {
public:
	Bloom(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir);
	~Bloom();
	Bloom(const Bloom&) = delete;
	Bloom& operator=(const Bloom&) = delete;

	// Whether bloom.wgsl or its pipelines are still being made. Polls them without waiting.
	[[nodiscard]] bool Compiling() { return Poll() == gfx::BuildState::Pending; }
	// Makes the textures for `color`, a target of this size and sample count, unless they are there. False when it's
	// still Compiling or that failed: this Frame has no bloom.
	bool Prepare(const wgpu::TextureView& color, uint32_t width, uint32_t height, uint32_t samples);
	// Frees the textures.
	void Release();
	// What the scene's pass resolves its samples into; null when it has one a pixel, and the chain reads the target.
	[[nodiscard]] const wgpu::TextureView& ResolveTarget() const { return resolved_; }
	// Records the chain's passes, timed as one. `exposure` is a scale.
	void Encode(const wgpu::CommandEncoder& encoder, gfx::GpuTimer& timer, float exposure);

	// The bind group that holds the blurred light, and its layout: bloom.wgsl's group.
	[[nodiscard]] const wgpu::BindGroup& Group() const {
		return groups_.empty() ? standIn_ : groups_[chain_.first + 1];
	}
	[[nodiscard]] const wgpu::BindGroupLayout& GroupLayout() const { return groupLayout_; }

private:
	void MakePipelines();
	// Failed when any of it did.
	gfx::BuildState Poll();
	[[nodiscard]] wgpu::BindGroup MakeGroup(const wgpu::TextureView& read) const;

	gfx::Gpu gpu_;
	std::unique_ptr<gfx::ShaderBuild> shader_;
	bool started_{false}; // the pipelines are made, which waits for the shader
	wgpu::BindGroupLayout groupLayout_;
	wgpu::PipelineLayout layout_;
	gfx::PipelineBuild firstPipeline_;
	gfx::PipelineBuild downPipeline_;
	gfx::PipelineBuild upPipeline_;
	wgpu::Sampler sampler_;
	wgpu::Buffer params_;
	wgpu::BindGroup standIn_;

	// Null and empty while released.
	BloomChain chain_;
	wgpu::TextureView color_; // the target they were made for
	wgpu::Texture resolve_;
	wgpu::TextureView resolved_;
	wgpu::Texture texture_;
	std::vector<wgpu::TextureView> mips_;
	std::vector<wgpu::BindGroup> groups_; // [0] reads the scene's light, [i + 1] mip i
};

} // namespace engine::render
