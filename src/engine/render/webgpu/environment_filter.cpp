#include "environment_filter.hpp"

#include <array>
#include <bit>
#include <cstring>
#include <utility>

#include <glm/vec4.hpp>
#include <spdlog/spdlog.h>

#include "engine/core/srgb.hpp"

namespace engine::render {

namespace {

// The cube's first mip, a side in texels, and its last.
#if defined(__EMSCRIPTEN__)
constexpr uint32_t kCubeSize = 128;
#else
constexpr uint32_t kCubeSize = 256;
#endif
constexpr uint32_t kSmallestMip = 8; // enough for what a surface of roughness 1 reflects
constexpr uint32_t kFaces = 6;
constexpr auto kFormat = wgpu::TextureFormat::RGBA16Float;

constexpr uint32_t kCubeMips = std::bit_width(kCubeSize / kSmallestMip);
constexpr uint32_t kSourceMips = std::bit_width(kCubeSize); // down to one texel

// One step's block, laid out as environment.wgsl's Step.
struct StepUniforms {
	glm::vec4 sky;
	glm::vec4 horizon;
	glm::vec4 ground;
	float size;
	float roughness;
	float source_size;
	float padding{0.0F};
};
static_assert(sizeof(StepUniforms) == 64, "StepUniforms follows environment.wgsl's Step");

wgpu::Texture MakeCube(const wgpu::Device& device, const char* label, const uint32_t mips) {
	const wgpu::TextureDescriptor descriptor{
		.label = label,
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::RenderAttachment,
		.size = {.width = kCubeSize, .height = kCubeSize, .depthOrArrayLayers = kFaces},
		.format = kFormat,
		.mipLevelCount = mips,
	};
	return device.CreateTexture(&descriptor);
}

// Mips [first, first + count) of `cube`, to sample.
wgpu::TextureView CubeMips(const wgpu::Texture& cube, const uint32_t first, const uint32_t count) {
	const wgpu::TextureViewDescriptor descriptor{
		.dimension = wgpu::TextureViewDimension::Cube,
		.baseMipLevel = first,
		.mipLevelCount = count,
	};
	return cube.CreateView(&descriptor);
}

} // namespace

EnvironmentFilter::EnvironmentFilter(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir) : gpu_(gpu) {
	source_ = MakeCube(gpu_.device, "environment source", kSourceMips);
	cube_ = MakeCube(gpu_.device, "environment", kCubeMips);

	std::array<wgpu::BindGroupLayoutEntry, 3> entries{};
	for (uint32_t i = 0; i < entries.size(); ++i) {
		entries[i].binding = i;
		entries[i].visibility = wgpu::ShaderStage::Fragment;
	}
	entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
	entries[0].buffer.minBindingSize = sizeof(StepUniforms);
	entries[1].texture.sampleType = wgpu::TextureSampleType::Float;
	entries[1].texture.viewDimension = wgpu::TextureViewDimension::Cube;
	entries[2].sampler.type = wgpu::SamplerBindingType::Filtering;
	const wgpu::BindGroupLayoutDescriptor group{.entryCount = entries.size(), .entries = entries.data()};
	groupLayout_ = gpu_.device.CreateBindGroupLayout(&group);
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &groupLayout_};
	layout_ = gpu_.device.CreatePipelineLayout(&layout);

	const wgpu::SamplerDescriptor trilinear{
		.magFilter = wgpu::FilterMode::Linear,
		.minFilter = wgpu::FilterMode::Linear,
		.mipmapFilter = wgpu::MipmapFilterMode::Linear,
	};
	sampler_ = gpu_.device.CreateSampler(&trilinear);
	const wgpu::BufferDescriptor params{
		.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
		.size = (kSourceMips + kCubeMips) * gfx::kUniformStride,
	};
	params_ = gpu_.device.CreateBuffer(&params);

	// A step can't sample the mip it draws, so the first one, which samples nothing, is handed the next mip.
	AddStep(sourcePipeline_, CubeMips(source_, 1, 1), source_, 0, 0.0F);
	for (uint32_t mip = 1; mip < kSourceMips; ++mip) {
		AddStep(downsamplePipeline_, CubeMips(source_, mip - 1, 1), source_, mip, 0.0F);
	}
	for (uint32_t mip = 0; mip < kCubeMips; ++mip) {
		const float roughness = static_cast<float>(mip) / static_cast<float>(kCubeMips - 1);
		AddStep(filterPipeline_, CubeMips(source_, 0, kSourceMips), cube_, mip, roughness);
	}

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kEnvironmentShaderFile); !loaded) {
		spdlog::error("[render] {}; surfaces reflect no environment", loaded.error());
		return;
	}
	shader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kEnvironmentShaderFile);
}

void EnvironmentFilter::AddStep(
	const wgpu::RenderPipeline& pipeline,
	const wgpu::TextureView& read,
	const wgpu::Texture& written,
	const uint32_t mip,
	const float roughness
) {
	std::array<wgpu::TextureView, kFaces> faces;
	for (uint32_t face = 0; face < kFaces; ++face) {
		const wgpu::TextureViewDescriptor target{
			.dimension = wgpu::TextureViewDimension::e2D,
			.baseMipLevel = mip,
			.mipLevelCount = 1,
			.baseArrayLayer = face,
			.arrayLayerCount = 1,
		};
		faces[face] = written.CreateView(&target);
	}
	const std::array<wgpu::BindGroupEntry, 3> entries{{
		{.binding = 0, .buffer = params_, .offset = steps_.size() * gfx::kUniformStride, .size = sizeof(StepUniforms)},
		{.binding = 1, .textureView = read},
		{.binding = 2, .sampler = sampler_},
	}};
	const wgpu::BindGroupDescriptor descriptor{
		.layout = groupLayout_,
		.entryCount = entries.size(),
		.entries = entries.data(),
	};
	steps_.push_back({
		.pipeline = &pipeline,
		.group = gpu_.device.CreateBindGroup(&descriptor),
		.faces = std::move(faces),
		.size = kCubeSize >> mip,
		.roughness = roughness,
	});
}

bool EnvironmentFilter::Compiling() {
	if (ready_ || shader_ == nullptr) return false;
	const gfx::BuildState state = shader_->Poll(gpu_.instance);
	if (state != gfx::BuildState::Ready) return state == gfx::BuildState::Pending;
	const auto make = [this](const char* entry_point) {
		const wgpu::ColorTargetState target{.format = kFormat};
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
		return gpu_.device.CreateRenderPipeline(&descriptor);
	};
	sourcePipeline_ = make("fs_source");
	downsamplePipeline_ = make("fs_downsample");
	filterPipeline_ = make("fs_filter");
	ready_ = true;
	return false;
}

bool EnvironmentFilter::Encode(
	const RenderEnvironment& environment,
	const wgpu::CommandEncoder& encoder,
	gfx::GpuTimer& timer
) {
	if (Holds(environment) || Compiling() || !ready_) return false;
	version_ = environment.version;

	std::vector<uint8_t> blocks(steps_.size() * gfx::kUniformStride);
	for (size_t i = 0; i < steps_.size(); ++i) {
		const StepUniforms uniforms{
			.sky = glm::vec4(core::ToLinear(environment.sky), 0.0F),
			.horizon = glm::vec4(core::ToLinear(environment.horizon), 0.0F),
			.ground = glm::vec4(core::ToLinear(environment.ground), 0.0F),
			.size = static_cast<float>(steps_[i].size),
			.roughness = steps_[i].roughness,
			.source_size = static_cast<float>(kCubeSize),
		};
		std::memcpy(blocks.data() + i * gfx::kUniformStride, &uniforms, sizeof(uniforms));
	}
	gpu_.queue.WriteBuffer(params_, 0, blocks.data(), blocks.size());

	// Render passes rather than one compute pass: SwiftShader (Chrome's software adapter) reads garbage along the edges of
	// a cube's faces after a compute shader wrote them.
	const auto passes = static_cast<uint32_t>(steps_.size()) * kFaces;
	uint32_t index = 0;
	for (const Step& step : steps_) {
		for (uint32_t face = 0; face < kFaces; ++face) {
			const wgpu::RenderPassColorAttachment color{
				.view = step.faces[face],
				.loadOp = wgpu::LoadOp::Clear,
				.storeOp = wgpu::StoreOp::Store,
			};
			const wgpu::RenderPassDescriptor descriptor{
				.label = "environment",
				.colorAttachmentCount = 1,
				.colorAttachments = &color,
				.timestampWrites = timer.TimePass("environment", index++, passes),
			};
			const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
			pass.SetPipeline(*step.pipeline);
			pass.SetBindGroup(0, step.group);
			pass.Draw(3, 1, 0, face);
			pass.End();
		}
	}
	return true;
}

} // namespace engine::render
