#include "environment_filter.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <string>
#include <utility>

#include <glm/gtc/packing.hpp>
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
// An image's size at the cube's resolution: a bigger one is averaged down first, or its sun could fall between samples.
constexpr int kImageHeight = 2 * kCubeSize;
constexpr int kImageWidth = 2 * kImageHeight;
constexpr int kDiffuseHeight = 32; // and as its diffuse light is summed
constexpr int kDiffuseWidth = 2 * kDiffuseHeight;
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
	float rotation;
	uint32_t has_image;
	glm::vec3 padding{0.0F};
};
static_assert(sizeof(StepUniforms) == 80, "StepUniforms follows environment.wgsl's Step");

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

wgpu::Texture MakeImage(const gfx::Gpu& gpu, const LightImage& image) {
	std::vector<uint64_t> texels(image.light.size());
	std::ranges::transform(image.light, texels.begin(), [](const glm::vec3 light) {
		return glm::packHalf4x16(glm::vec4(light, 1.0F));
	});
	const wgpu::TextureDescriptor descriptor{
		.label = "environment image",
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = {.width = static_cast<uint32_t>(image.width), .height = static_cast<uint32_t>(image.height)},
		.format = kFormat,
	};
	const wgpu::Texture texture = gpu.device.CreateTexture(&descriptor);
	const wgpu::TexelCopyTextureInfo destination{.texture = texture};
	const wgpu::TexelCopyBufferLayout layout{
		.bytesPerRow = descriptor.size.width * static_cast<uint32_t>(sizeof(uint64_t)),
		.rowsPerImage = descriptor.size.height,
	};
	gpu.queue.WriteTexture(&destination, texels.data(), texels.size() * sizeof(uint64_t), &layout, &descriptor.size);
	return texture;
}

} // namespace

EnvironmentFilter::EnvironmentFilter(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir) : gpu_(gpu) {
	source_ = MakeCube(gpu_.device, "environment source", kSourceMips);
	cube_ = MakeCube(gpu_.device, "environment", kCubeMips);

	std::array<wgpu::BindGroupLayoutEntry, 4> entries{};
	for (uint32_t i = 0; i < entries.size(); ++i) {
		entries[i].binding = i;
		entries[i].visibility = wgpu::ShaderStage::Fragment;
	}
	entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
	entries[0].buffer.minBindingSize = sizeof(StepUniforms);
	entries[1].texture.sampleType = wgpu::TextureSampleType::Float;
	entries[1].texture.viewDimension = wgpu::TextureViewDimension::Cube;
	entries[2].sampler.type = wgpu::SamplerBindingType::Filtering;
	entries[3].texture.sampleType = wgpu::TextureSampleType::Float;
	entries[3].texture.viewDimension = wgpu::TextureViewDimension::e2D;
	const wgpu::BindGroupLayoutDescriptor group{.entryCount = entries.size(), .entries = entries.data()};
	groupLayout_ = gpu_.device.CreateBindGroupLayout(&group);
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &groupLayout_};
	layout_ = gpu_.device.CreatePipelineLayout(&layout);

	const wgpu::SamplerDescriptor trilinear{
		.addressModeU = wgpu::AddressMode::Repeat, // an image's left edge meets its right; a cube ignores it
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
	imageView_ = MakeImage(gpu_, {.width = 1, .height = 1, .light = {glm::vec3{0.0F}}}).CreateView();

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
	const gfx::PipelineBuild& pipeline,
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
	steps_.push_back({
		.pipeline = &pipeline,
		.group = MakeGroup(steps_.size(), read),
		.faces = std::move(faces),
		.size = kCubeSize >> mip,
		.roughness = roughness,
	});
}

wgpu::BindGroup EnvironmentFilter::MakeGroup(const size_t step, const wgpu::TextureView& read) const {
	const std::array<wgpu::BindGroupEntry, 4> entries{{
		{.binding = 0, .buffer = params_, .offset = step * gfx::kUniformStride, .size = sizeof(StepUniforms)},
		{.binding = 1, .textureView = read},
		{.binding = 2, .sampler = sampler_},
		{.binding = 3, .textureView = imageView_},
	}};
	const wgpu::BindGroupDescriptor descriptor{
		.layout = groupLayout_,
		.entryCount = entries.size(),
		.entries = entries.data(),
	};
	return gpu_.device.CreateBindGroup(&descriptor);
}

void EnvironmentFilter::UploadImage(const assets::ImageData& image) {
	const LightImage fitted = ShrinkLight(image.light, image.width, image.height, kImageWidth, kImageHeight);
	smallImage_ = ShrinkLight(fitted.light, fitted.width, fitted.height, kDiffuseWidth, kDiffuseHeight);
	imageView_ = MakeImage(gpu_, fitted).CreateView();
	steps_.front().group = MakeGroup(0, CubeMips(source_, 1, 1)); // the one step that reads it
}

void EnvironmentFilter::Sync(const RenderEnvironment& environment, const assets::ImageData* image) {
	if (diffuseVersion_ == environment.version) return;
	diffuseVersion_ = environment.version;
	if (image == nullptr || image->light.empty()) {
		smallImage_ = {};
		image_ = 0;
	}
	else if (image_ != environment.image || imageVersion_ != environment.image_version) {
		UploadImage(*image);
		image_ = environment.image;
		imageVersion_ = environment.image_version;
	}
	diffuse_ = image_ != 0 ? ImageDiffuse(smallImage_, environment.rotation) : GradientDiffuse(environment);
}

void EnvironmentFilter::MakePipelines() {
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
		return gfx::PipelineBuild(gpu_, descriptor, std::string("environment ") + entry_point);
	};
	sourcePipeline_ = make("fs_source");
	downsamplePipeline_ = make("fs_downsample");
	filterPipeline_ = make("fs_filter");
}

gfx::BuildState EnvironmentFilter::Poll() {
	if (shader_ == nullptr) return gfx::BuildState::Failed;
	if (const auto state = shader_->Poll(gpu_.instance); state != gfx::BuildState::Ready) return state;
	if (!started_) MakePipelines();
	started_ = true;
	gfx::BuildState all = gfx::BuildState::Ready;
	for (gfx::PipelineBuild* pipeline : {&sourcePipeline_, &downsamplePipeline_, &filterPipeline_}) {
		const gfx::BuildState state = pipeline->Poll(gpu_.instance);
		if (state != gfx::BuildState::Ready) all = state;
	}
	return all;
}

bool EnvironmentFilter::Encode(
	const RenderEnvironment& environment,
	const wgpu::CommandEncoder& encoder,
	gfx::GpuTimer& timer
) {
	if (Holds(environment) || Poll() != gfx::BuildState::Ready) return false;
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
			.rotation = environment.rotation,
			.has_image = image_ != 0 ? 1U : 0U,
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
			pass.SetPipeline(step.pipeline->Pipeline());
			pass.SetBindGroup(0, step.group);
			pass.Draw(3, 1, 0, face);
			pass.End();
		}
	}
	return true;
}

} // namespace engine::render
