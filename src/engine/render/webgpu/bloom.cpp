#include "bloom.hpp"

#include <algorithm>
#include <array>
#include <string>

#include <spdlog/spdlog.h>

namespace engine::render {

namespace {

// Laid out as bloom.wgsl's Bloom.
struct BloomUniforms {
	float exposure{1.0F};
	float radius{1.0F};
	float padding[2]{};
};
static_assert(sizeof(BloomUniforms) == 16, "BloomUniforms follows bloom.wgsl's Bloom");

wgpu::Texture MakeTarget(
	const wgpu::Device& device,
	const char* label,
	const uint32_t width,
	const uint32_t height,
	const uint32_t mips
) {
	const wgpu::TextureDescriptor descriptor{
		.label = label,
		.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
		.size = {.width = width, .height = height},
		.format = gfx::kColorFormat,
		.mipLevelCount = mips,
	};
	return device.CreateTexture(&descriptor);
}

} // namespace

Bloom::Bloom(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir) : gpu_(gpu) {
	std::array<wgpu::BindGroupLayoutEntry, 3> entries{};
	for (uint32_t i = 0; i < entries.size(); ++i) {
		entries[i].binding = i;
		entries[i].visibility = wgpu::ShaderStage::Fragment;
	}
	entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
	entries[0].buffer.minBindingSize = sizeof(BloomUniforms);
	entries[1].texture.sampleType = wgpu::TextureSampleType::Float;
	entries[2].sampler.type = wgpu::SamplerBindingType::Filtering;
	const wgpu::BindGroupLayoutDescriptor group{.entryCount = entries.size(), .entries = entries.data()};
	groupLayout_ = gpu_.device.CreateBindGroupLayout(&group);
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &groupLayout_};
	layout_ = gpu_.device.CreatePipelineLayout(&layout);

	const wgpu::SamplerDescriptor linear{
		.magFilter = wgpu::FilterMode::Linear,
		.minFilter = wgpu::FilterMode::Linear,
	};
	sampler_ = gpu_.device.CreateSampler(&linear);
	const wgpu::BufferDescriptor params{
		.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
		.size = sizeof(BloomUniforms),
	};
	params_ = gpu_.device.CreateBuffer(&params);
	standIn_ = MakeGroup(MakeTarget(gpu_.device, "no bloom", 1, 1, 1).CreateView());

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kBloomShaderFile); !loaded) {
		spdlog::error("[render] {}; nothing glows", loaded.error());
		return;
	}
	shader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kBloomShaderFile);
}

Bloom::~Bloom() { Release(); }

wgpu::BindGroup Bloom::MakeGroup(const wgpu::TextureView& read) const {
	const std::array<wgpu::BindGroupEntry, 3> entries{{
		{.binding = 0, .buffer = params_, .size = sizeof(BloomUniforms)},
		{.binding = 1, .textureView = read},
		{.binding = 2, .sampler = sampler_},
	}};
	const wgpu::BindGroupDescriptor descriptor{
		.layout = groupLayout_,
		.entryCount = entries.size(),
		.entries = entries.data(),
	};
	return gpu_.device.CreateBindGroup(&descriptor);
}

void Bloom::MakePipelines() {
	const auto make = [this](const char* entry_point, const wgpu::BlendState* blend) {
		const wgpu::ColorTargetState target{.format = gfx::kColorFormat, .blend = blend};
		const wgpu::FragmentState fragment{
			.module = shader_->Module(),
			.entryPoint = entry_point,
			.targetCount = 1,
			.targets = &target,
		};
		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = entry_point;
		descriptor.layout = layout_;
		descriptor.vertex.module = shader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.fragment = &fragment;
		return gfx::PipelineBuild(gpu_, descriptor, std::string("bloom ") + entry_point);
	};
	const wgpu::BlendComponent by_constant{
		.srcFactor = wgpu::BlendFactor::Constant,
		.dstFactor = wgpu::BlendFactor::OneMinusConstant,
	};
	const wgpu::BlendState mix{.color = by_constant, .alpha = by_constant};
	firstPipeline_ = make("fs_first", nullptr);
	downPipeline_ = make("fs_down", nullptr);
	upPipeline_ = make("fs_up", &mix);
}

gfx::BuildState Bloom::Poll() {
	if (shader_ == nullptr) return gfx::BuildState::Failed;
	if (const auto state = shader_->Poll(gpu_.instance); state != gfx::BuildState::Ready) return state;
	if (!started_) MakePipelines();
	started_ = true;
	gfx::BuildState all = gfx::BuildState::Ready;
	for (gfx::PipelineBuild* pipeline : {&firstPipeline_, &downPipeline_, &upPipeline_}) {
		const gfx::BuildState state = pipeline->Poll(gpu_.instance);
		if (state != gfx::BuildState::Ready) all = state;
	}
	return all;
}

void Bloom::Release() {
	// Destroyed, not just dropped: a browser frees a dropped texture only when it next collects garbage, and a window
	// being resized makes new ones every Frame.
	if (resolve_) resolve_.Destroy();
	if (texture_) texture_.Destroy();
	resolve_ = nullptr;
	resolved_ = nullptr;
	texture_ = nullptr;
	mips_.clear();
	groups_.clear();
	color_ = nullptr;
}

bool Bloom::Prepare(
	const wgpu::TextureView& color,
	const uint32_t width,
	const uint32_t height,
	const uint32_t samples
) {
	if (Poll() != gfx::BuildState::Ready) return false;
	if (color_ && color_.Get() == color.Get()) return true;
	Release();
	color_ = color;
	chain_ = BloomChainOf(width, height);
	if (samples > 1) {
		resolve_ = MakeTarget(gpu_.device, "bloom resolve", width, height, 1);
		resolved_ = resolve_.CreateView();
	}
	texture_ = MakeTarget(gpu_.device, "bloom", std::max(width / 2, 1U), std::max(height / 2, 1U), chain_.mips);
	groups_.push_back(MakeGroup(samples > 1 ? resolved_ : color));
	for (uint32_t mip = 0; mip < chain_.mips; ++mip) {
		const wgpu::TextureViewDescriptor one{.baseMipLevel = mip, .mipLevelCount = 1};
		mips_.push_back(texture_.CreateView(&one));
		groups_.push_back(MakeGroup(mips_.back()));
	}
	return true;
}

void Bloom::Encode(const wgpu::CommandEncoder& encoder, gfx::GpuTimer& timer, const float exposure) {
	const BloomUniforms uniforms{.exposure = exposure, .radius = chain_.radius};
	gpu_.queue.WriteBuffer(params_, 0, &uniforms, sizeof(uniforms));

	const uint32_t last = chain_.mips - 1;
	const uint32_t count = chain_.mips + last - chain_.first;
	uint32_t index = 0;
	const auto draw =
		[&](const gfx::PipelineBuild& pipeline, const wgpu::BindGroup& read, const uint32_t mip, const float blend) {
			const wgpu::RenderPassColorAttachment target{
				.view = mips_[mip],
				.loadOp = blend < 1.0F ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear,
				.storeOp = wgpu::StoreOp::Store,
			};
			const wgpu::RenderPassDescriptor descriptor{
				.label = "bloom",
				.colorAttachmentCount = 1,
				.colorAttachments = &target,
				.timestampWrites = timer.TimePass("bloom", index++, count),
			};
			const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
			const wgpu::Color share{.r = blend, .g = blend, .b = blend, .a = blend};
			pass.SetBlendConstant(&share);
			pass.SetPipeline(pipeline.Pipeline());
			pass.SetBindGroup(0, read);
			pass.Draw(3);
			pass.End();
		};
	for (uint32_t mip = 0; mip <= last; ++mip) {
		draw(mip == 0 ? firstPipeline_ : downPipeline_, groups_[mip], mip, 1.0F);
	}
	for (uint32_t mip = last; mip-- > chain_.first;) {
		draw(upPipeline_, groups_[mip + 2], mip, BloomBlend(chain_, mip));
	}
}

} // namespace engine::render
