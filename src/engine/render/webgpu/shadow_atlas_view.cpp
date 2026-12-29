#include "shadow_atlas_view.hpp"

#include <utility>

#include <spdlog/spdlog.h>

namespace engine::render {

namespace {

constexpr uint32_t kPictureSize = 512; // texels a side
constexpr auto kPictureFormat = wgpu::TextureFormat::RGBA8Unorm;

} // namespace

ShadowAtlasView::ShadowAtlasView(gfx::Gpu gpu, std::filesystem::path shader_dir) :
		gpu_(std::move(gpu)), shaderDir_(std::move(shader_dir)) {}

void ShadowAtlasView::Make() {
	const wgpu::TextureDescriptor picture{
		.label = "shadow atlas view",
		.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
		.size = {.width = kPictureSize, .height = kPictureSize},
		.format = kPictureFormat,
	};
	picture_ = gpu_.device.CreateTexture(&picture).CreateView();

	wgpu::BindGroupLayoutEntry atlas;
	atlas.binding = 0;
	atlas.visibility = wgpu::ShaderStage::Fragment;
	atlas.texture.sampleType = wgpu::TextureSampleType::Depth;
	atlas.texture.viewDimension = wgpu::TextureViewDimension::e2D;
	const wgpu::BindGroupLayoutDescriptor layout{.entryCount = 1, .entries = &atlas};
	groupLayout_ = gpu_.device.CreateBindGroupLayout(&layout);

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shaderDir_ / gfx::kShadowAtlasViewShaderFile); !loaded) {
		spdlog::error("[render] {}; the shadow atlas view stays black", loaded.error());
		return;
	}
	shader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kShadowAtlasViewShaderFile);
}

void ShadowAtlasView::Draw(const wgpu::CommandEncoder& encoder, const wgpu::TextureView& atlas) {
	if (!picture_) Make();
	if (!started_ && shader_ != nullptr && shader_->Poll(gpu_.instance) == gfx::BuildState::Ready) {
		started_ = true;
		const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &groupLayout_};
		const wgpu::ColorTargetState target{.format = kPictureFormat};
		const wgpu::FragmentState fragment{
			.module = shader_->Module(),
			.entryPoint = "fs_main",
			.targetCount = 1,
			.targets = &target,
		};
		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = "shadow atlas view";
		descriptor.layout = gpu_.device.CreatePipelineLayout(&layout);
		descriptor.vertex.module = shader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.fragment = &fragment;
		pipeline_ = gfx::PipelineBuild(gpu_, descriptor, "shadow atlas view");
	}
	const bool ready = started_ && pipeline_.Poll(gpu_.instance) == gfx::BuildState::Ready;

	const wgpu::RenderPassColorAttachment color{
		.view = picture_,
		.loadOp = wgpu::LoadOp::Clear,
		.storeOp = wgpu::StoreOp::Store,
		.clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0},
	};
	const wgpu::RenderPassDescriptor descriptor{
		.label = "shadow atlas view",
		.colorAttachmentCount = 1,
		.colorAttachments = &color,
	};
	const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
	if (atlas && ready) {
		const wgpu::BindGroupEntry entry{.binding = 0, .textureView = atlas};
		const wgpu::BindGroupDescriptor group{.layout = groupLayout_, .entryCount = 1, .entries = &entry};
		pass.SetPipeline(pipeline_.Pipeline());
		pass.SetBindGroup(0, gpu_.device.CreateBindGroup(&group));
		pass.Draw(3);
	}
	pass.End();
}

} // namespace engine::render
