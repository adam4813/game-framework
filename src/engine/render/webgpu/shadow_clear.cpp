#include "shadow_clear.hpp"

#include <spdlog/spdlog.h>

namespace engine::render {

ShadowClear::ShadowClear(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir) : gpu_(gpu) {
	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kShadowClearShaderFile); !loaded) {
		spdlog::error("[render] {}; every shadow map is drawn each Frame", loaded.error());
		return;
	}
	shader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kShadowClearShaderFile);
}

bool ShadowClear::Ready() {
	if (!started_ && shader_ != nullptr && shader_->Poll(gpu_.instance) == gfx::BuildState::Ready) {
		started_ = true;
		const wgpu::PipelineLayoutDescriptor layout{};
		wgpu::DepthStencilState depth;
		depth.format = gfx::kDepthFormat;
		depth.depthWriteEnabled = wgpu::OptionalBool::True;
		depth.depthCompare = wgpu::CompareFunction::Always;
		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = "shadow clear";
		descriptor.layout = gpu_.device.CreatePipelineLayout(&layout);
		descriptor.vertex.module = shader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.depthStencil = &depth;
		pipeline_ = gfx::PipelineBuild(gpu_, descriptor, "shadow clear");
	}
	return started_ && pipeline_.Poll(gpu_.instance) == gfx::BuildState::Ready;
}

void ShadowClear::Draw(const wgpu::RenderPassEncoder& pass) const {
	pass.SetPipeline(pipeline_.Pipeline());
	pass.Draw(3);
}

} // namespace engine::render
