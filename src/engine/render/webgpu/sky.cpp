#include "sky.hpp"

#include <array>

#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>
#include <spdlog/spdlog.h>

namespace engine::render {

namespace {

// Laid out as sky.wgsl's Sky.
struct SkyUniforms {
	glm::vec4 forward;
	glm::vec4 right;
	glm::vec4 up;
};
static_assert(sizeof(SkyUniforms) == 48);

} // namespace

Sky::Sky(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir, const wgpu::Texture& cube) : gpu_(gpu) {
	std::array<wgpu::BindGroupLayoutEntry, 3> bindings{};
	bindings[0].binding = 0;
	bindings[0].visibility = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
	bindings[0].buffer.type = wgpu::BufferBindingType::Uniform;
	bindings[0].buffer.minBindingSize = sizeof(SkyUniforms);
	bindings[1].binding = 1;
	bindings[1].visibility = wgpu::ShaderStage::Fragment;
	bindings[1].texture.sampleType = wgpu::TextureSampleType::Float;
	bindings[1].texture.viewDimension = wgpu::TextureViewDimension::Cube;
	bindings[2].binding = 2;
	bindings[2].visibility = wgpu::ShaderStage::Fragment;
	bindings[2].sampler.type = wgpu::SamplerBindingType::Filtering;
	const wgpu::BindGroupLayoutDescriptor group_layout{.entryCount = bindings.size(), .entries = bindings.data()};
	const wgpu::BindGroupLayout group = gpu_.device.CreateBindGroupLayout(&group_layout);
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &group};
	layout_ = gpu_.device.CreatePipelineLayout(&layout);

	const wgpu::BufferDescriptor uniforms{
		.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
		.size = sizeof(SkyUniforms),
	};
	uniforms_ = gpu_.device.CreateBuffer(&uniforms);
	const wgpu::TextureViewDescriptor view{.dimension = wgpu::TextureViewDimension::Cube};
	const wgpu::SamplerDescriptor linear{
		.magFilter = wgpu::FilterMode::Linear,
		.minFilter = wgpu::FilterMode::Linear,
	};
	const std::array<wgpu::BindGroupEntry, 3> entries{{
		{.binding = 0, .buffer = uniforms_, .size = sizeof(SkyUniforms)},
		{.binding = 1, .textureView = cube.CreateView(&view)},
		{.binding = 2, .sampler = gpu_.device.CreateSampler(&linear)},
	}};
	const wgpu::BindGroupDescriptor descriptor{
		.layout = group,
		.entryCount = entries.size(),
		.entries = entries.data(),
	};
	group_ = gpu_.device.CreateBindGroup(&descriptor);

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kSkyShaderFile); !loaded) {
		spdlog::error("[render] {}; no sky shows", loaded.error());
		return;
	}
	shader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kSkyShaderFile);
}

const wgpu::RenderPipeline* Sky::Pipeline(const uint32_t samples) {
	if (shader_ == nullptr || shader_->Poll(gpu_.instance) != gfx::BuildState::Ready) return nullptr;
	auto [it, added] = pipelines_.try_emplace(samples);
	if (added) {
		const wgpu::ColorTargetState target{.format = gfx::kColorFormat};
		const wgpu::FragmentState fragment{
			.module = shader_->Module(),
			.entryPoint = "fs_main",
			.targetCount = 1,
			.targets = &target,
		};
		wgpu::DepthStencilState depth;
		depth.format = gfx::kDepthFormat;
		depth.depthWriteEnabled = wgpu::OptionalBool::False;
		depth.depthCompare = wgpu::CompareFunction::GreaterEqual; // reversed-Z, at the depth the target is cleared to

		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = "sky";
		descriptor.layout = layout_;
		descriptor.vertex.module = shader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.depthStencil = &depth;
		descriptor.multisample.count = samples;
		descriptor.fragment = &fragment;
		it->second = gfx::PipelineBuild(gpu_, descriptor, "sky");
	}
	it->second.Poll(gpu_.instance);
	return it->second.Usable() ? &it->second.Pipeline() : nullptr;
}

bool Sky::Draw(const wgpu::RenderPassEncoder& pass, const View& view, const float intensity, const uint32_t samples) {
	const wgpu::RenderPipeline* pipeline = Pipeline(samples);
	if (pipeline == nullptr) return false;
	const glm::mat3 axes = glm::transpose(glm::mat3(view.view)); // the camera's right, up and back
	const bool parallel = view.projection == Projection::Orthographic;
	const SkyUniforms uniforms{
		.forward = glm::vec4(-axes[2], intensity),
		.right = glm::vec4(parallel ? glm::vec3{0.0F} : axes[0] / view.proj[0][0], 0.0F),
		.up = glm::vec4(parallel ? glm::vec3{0.0F} : axes[1] / view.proj[1][1], 0.0F),
	};
	gpu_.queue.WriteBuffer(uniforms_, 0, &uniforms, sizeof(uniforms));
	pass.SetPipeline(*pipeline);
	pass.SetBindGroup(0, group_);
	pass.Draw(3);
	return true;
}

} // namespace engine::render
