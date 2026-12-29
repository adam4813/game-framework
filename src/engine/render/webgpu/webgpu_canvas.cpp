#include "webgpu_canvas.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <tuple>

#include <spdlog/spdlog.h>

#include "engine/font/font.hpp"
#include "engine/profiling/profiling.hpp"

namespace engine::render {

namespace {

constexpr uint32_t kQuadVertices = 6; // canvas.wgsl's two triangles a quad
constexpr uint64_t kInitialInstances = 256;
constexpr uint64_t kSurfaceUniformSize = 16; // canvas.wgsl's Surface (a vec2f), rounded to 16 bytes

wgpu::BindGroupLayoutEntry TextureEntry(const uint32_t binding) {
	wgpu::BindGroupLayoutEntry entry;
	entry.binding = binding;
	entry.visibility = wgpu::ShaderStage::Fragment;
	entry.texture.sampleType = wgpu::TextureSampleType::Float;
	return entry;
}

// How a font's atlas is sampled: linearly, so the field is smooth between texels, and clamped.
constexpr assets::TextureSampler kAtlasSampler{
	.filter = assets::TextureFilter::Linear,
	.wrap = assets::TextureWrap::Clamp,
};

// Builds font Asset `asset`'s atlas from its file (the engine's own when it has no path) and uploads it.
WebGpuCanvas::GpuFont UploadFont(const gfx::Gpu& gpu, const FrameAsset& asset) {
	WebGpuCanvas::GpuFont out;
	if (asset.data != nullptr) out.font.metrics = *static_cast<const font::FontMetrics*>(asset.data);
	std::vector<uint8_t> file;
	std::span<const uint8_t> bytes = font::EngineFontFile();
	if (asset.path != nullptr) {
		file = font::ReadFontFile(*asset.path);
		bytes = file;
	}
	std::optional<font::SdfAtlas> atlas = font::BuildSdfAtlas(bytes);
	if (!atlas || atlas->height <= 0) return out;
	out.font.atlas = std::move(*atlas);
	font::SdfAtlas& built = out.font.atlas;
	const wgpu::Extent3D size{
		.width = static_cast<uint32_t>(built.width),
		.height = static_cast<uint32_t>(built.height)
	};
	const wgpu::TextureDescriptor descriptor{
		.label = "font atlas",
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = size,
		.format = wgpu::TextureFormat::R8Unorm,
	};
	const wgpu::Texture texture = gpu.device.CreateTexture(&descriptor);
	out.atlas = {
		.textures = {texture},
		.views = {texture.CreateView()},
		.width = built.width,
		.height = built.height,
		.sampler = kAtlasSampler,
		.has_pixels = true,
	};
	const wgpu::TexelCopyTextureInfo destination{.texture = texture};
	const wgpu::TexelCopyBufferLayout layout{.bytesPerRow = size.width, .rowsPerImage = size.height};
	gpu.queue.WriteTexture(&destination, built.pixels.data(), built.pixels.size(), &layout, &size);
	built.pixels = {}; // on the GPU now; the glyphs are what the CPU reads
	return out;
}

} // namespace

WebGpuCanvas::WebGpuCanvas(
	const gfx::Gpu& gpu,
	const wgpu::TextureFormat target_format,
	const std::filesystem::path& shader_dir
) : gpu_(gpu), targetFormat_(target_format) {
	wgpu::BindGroupLayoutEntry surface;
	surface.binding = 0;
	surface.visibility = wgpu::ShaderStage::Vertex;
	surface.buffer.type = wgpu::BufferBindingType::Uniform;
	const wgpu::BindGroupLayoutDescriptor surface_group{.entryCount = 1, .entries = &surface};
	surfaceLayout_ = gpu_.device.CreateBindGroupLayout(&surface_group);

	wgpu::BindGroupLayoutEntry texture[2] = {TextureEntry(0), {}};
	texture[1].binding = 1;
	texture[1].visibility = wgpu::ShaderStage::Fragment;
	texture[1].sampler.type = wgpu::SamplerBindingType::Filtering;
	const wgpu::BindGroupLayoutDescriptor texture_group{.entryCount = 2, .entries = texture};
	textureLayout_ = gpu_.device.CreateBindGroupLayout(&texture_group);

	const wgpu::BindGroupLayout groups[2] = {surfaceLayout_, textureLayout_};
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 2, .bindGroupLayouts = groups};
	pipelineLayout_ = gpu_.device.CreatePipelineLayout(&layout);

	const wgpu::BufferDescriptor uniform{
		.usage = wgpu::BufferUsage::Uniform | wgpu::BufferUsage::CopyDst,
		.size = kSurfaceUniformSize,
	};
	surfaceBuffer_ = gpu_.device.CreateBuffer(&uniform);
	const wgpu::BindGroupEntry entry{.binding = 0, .buffer = surfaceBuffer_, .size = kSurfaceUniformSize};
	const wgpu::BindGroupDescriptor group{.layout = surfaceLayout_, .entryCount = 1, .entries = &entry};
	surfaceGroup_ = gpu_.device.CreateBindGroup(&group);

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kCanvasShaderFile); !loaded) {
		spdlog::error("[render] {}; nothing 2D shows", loaded.error());
		return;
	}
	shader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kCanvasShaderFile);
}

bool WebGpuCanvas::Compiling() {
	if (shader_ != nullptr && shader_->Poll(gpu_.instance) == gfx::BuildState::Pending) {
		return true;
	}
	std::ignore = Pipeline();
	return pipeline_ && pipeline_->Poll(gpu_.instance) == gfx::BuildState::Pending;
}

const wgpu::RenderPipeline* WebGpuCanvas::Pipeline() {
	if (shader_ == nullptr || shader_->Poll(gpu_.instance) != gfx::BuildState::Ready) return nullptr;
	if (!pipeline_) {
		const wgpu::VertexAttribute attributes[5] = {
			{.format = wgpu::VertexFormat::Float32x4, .offset = offsetof(CanvasInstance, quad), .shaderLocation = 0},
			{.format = wgpu::VertexFormat::Float32x4, .offset = offsetof(CanvasInstance, a), .shaderLocation = 1},
			{.format = wgpu::VertexFormat::Float32x4, .offset = offsetof(CanvasInstance, b), .shaderLocation = 2},
			{.format = wgpu::VertexFormat::Unorm8x4, .offset = offsetof(CanvasInstance, color), .shaderLocation = 3},
			{.format = wgpu::VertexFormat::Uint32, .offset = offsetof(CanvasInstance, shape), .shaderLocation = 4},
		};
		const wgpu::VertexBufferLayout buffer{
			.stepMode = wgpu::VertexStepMode::Instance,
			.arrayStride = sizeof(CanvasInstance),
			.attributeCount = 5,
			.attributes = attributes,
		};
		const wgpu::BlendState blend = gfx::AlphaBlend(); // on the surface's encoded values
		const wgpu::ColorTargetState target{.format = targetFormat_, .blend = &blend};
		const wgpu::FragmentState fragment{
			.module = shader_->Module(),
			.entryPoint = "fs_main",
			.targetCount = 1,
			.targets = &target,
		};
		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = "canvas";
		descriptor.layout = pipelineLayout_;
		descriptor.vertex.module = shader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.vertex.bufferCount = 1;
		descriptor.vertex.buffers = &buffer;
		descriptor.fragment = &fragment;
		pipeline_.emplace(gpu_, descriptor, "canvas");
	}
	return pipeline_->Poll(gpu_.instance) == gfx::BuildState::Ready ? &pipeline_->Pipeline() : nullptr;
}

void WebGpuCanvas::Prepare(
	const std::span<const ui::UIDrawCommand> commands,
	const window::CanvasFit& viewport,
	const glm::uvec2 surface
) {
	profiling::Zone _zone{"Renderer::Canvas"};
	BuildCanvasDraws(commands, viewport, draws_, [this](const uint64_t font) -> const CanvasFont* {
		const GpuFont* gpu_font = fonts_.Find(font);
		return gpu_font != nullptr ? &gpu_font->font : nullptr;
	});
	const glm::vec4 size{static_cast<float>(surface.x), static_cast<float>(surface.y), 0.0F, 0.0F};
	gpu_.queue.WriteBuffer(surfaceBuffer_, 0, &size, sizeof(size));
	if (draws_.instances.empty()) return;
	const uint64_t bytes = draws_.instances.size() * sizeof(CanvasInstance);
	if (!instanceBuffer_ || instanceBuffer_.GetSize() < bytes) {
		const wgpu::BufferDescriptor descriptor{
			.label = "canvas instances",
			.usage = wgpu::BufferUsage::Vertex | wgpu::BufferUsage::CopyDst,
			.size = std::bit_ceil(std::max(bytes, kInitialInstances * sizeof(CanvasInstance))),
		};
		instanceBuffer_ = gpu_.device.CreateBuffer(&descriptor);
	}
	gpu_.queue.WriteBuffer(instanceBuffer_, 0, draws_.instances.data(), bytes);
}

void WebGpuCanvas::SyncFonts(const std::span<const FrameAsset> assets) {
	fonts_.Sync(
		assets,
		assets::AssetType::Font,
		[&](const FrameAsset& asset) { return UploadFont(gpu_, asset); },
		[&](const FrameAsset&, GpuFont&) {},
		[&](const GpuFont&) { textureGroups_.clear(); } // its group holds its atlas's view
	);
}

const wgpu::BindGroup& WebGpuCanvas::TextureGroup(
	const uint64_t texture,
	const AssetCache<GpuTexture>& textures,
	const TextureSamplers& samplers,
	const wgpu::TextureView& white
) {
	const GpuFont* gpu_font = fonts_.Find(texture);
	const GpuTexture* gpu_texture = gpu_font != nullptr ? &gpu_font->atlas : textures.Find(texture);
	const bool loaded = gpu_texture != nullptr && gpu_texture->View(TexelRead::Stored);
	auto [it, added] = textureGroups_.try_emplace(loaded ? texture : 0);
	if (added) {
		const wgpu::BindGroupEntry entries[2] = {
			{.binding = 0, .textureView = loaded ? gpu_texture->View(TexelRead::Stored) : white},
			{.binding = 1, .sampler = samplers.For(loaded ? gpu_texture->sampler : assets::TextureSampler{})},
		};
		const wgpu::BindGroupDescriptor group{.layout = textureLayout_, .entryCount = 2, .entries = entries};
		it->second = gpu_.device.CreateBindGroup(&group);
	}
	return it->second;
}

bool WebGpuCanvas::Draw(
	const wgpu::RenderPassEncoder& pass,
	const AssetCache<GpuTexture>& textures,
	const TextureSamplers& samplers,
	const wgpu::TextureView& white
) {
	if (draws_.batches.empty()) return true;
	const wgpu::RenderPipeline* pipeline = Pipeline();
	if (pipeline == nullptr) return false;
	pass.SetPipeline(*pipeline);
	pass.SetBindGroup(0, surfaceGroup_);
	pass.SetVertexBuffer(0, instanceBuffer_);
	for (const CanvasBatch& batch : draws_.batches) {
		if (batch.scissor.width <= 0 || batch.scissor.height <= 0) continue; // a clip with nothing inside the Canvas
		pass.SetScissorRect(
			static_cast<uint32_t>(batch.scissor.x),
			static_cast<uint32_t>(batch.scissor.y),
			static_cast<uint32_t>(batch.scissor.width),
			static_cast<uint32_t>(batch.scissor.height)
		);
		pass.SetBindGroup(1, TextureGroup(batch.texture, textures, samplers, white));
		pass.Draw(kQuadVertices, batch.count, 0, batch.first);
	}
	return true;
}

} // namespace engine::render
