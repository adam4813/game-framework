#include "webgpu_renderer.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <ranges>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/packing.hpp>
#include <spdlog/spdlog.h>

#include "engine/profiling/profiling.hpp"
#include "engine/render/brdf_table.hpp"
#include "engine/render/environment_light.hpp"
#include "engine/render/frustum.hpp"
#include "engine/render/material_block.hpp"
#include "engine/render/part_material.hpp"
#include "engine/render/tone_curve.hpp"

namespace engine::render {

namespace {

// Room for this many materials and draws before their buffers first grow (each growth doubles).
constexpr uint64_t kInitialMaterials = 16;
constexpr uint64_t kInitialDraws = 256;
// Below this |determinant| a draw's model matrix has no usable inverse (a shape scaled flat).
constexpr float kSingularDeterminant = 1e-12F;

// What to clear the color target to so that `color` reaches the screen unchanged under `exposure` (a scale).
wgpu::Color ClearValue(const core::Rgba color, const float exposure) {
	const glm::vec3 light = InverseToneMap(core::ToLinear(color)) / exposure;
	return {.r = light.r, .g = light.g, .b = light.b, .a = color.a / double{core::kRgbaChannelMax}};
}

// Group 0's uniforms, laid out as bindings.wgsl's Frame.
struct FrameUniforms {
	glm::mat4 view_proj{1.0F};
	glm::vec4 eye{0.0F};
	glm::vec4 forward{0.0F};
	glm::vec4 viewport{0.0F};
	glm::vec4 sun_direction{0.0F};
	glm::vec4 sun_color{0.0F};
	glm::vec4 environment{0.0F};
	std::array<glm::vec4, std::tuple_size_v<DiffuseSh>> environment_diffuse{};
	glm::uvec4 cluster_grid{0U};
	glm::vec4 cluster_slice{0.0F};
	glm::uvec4 shadow{0U};
	glm::vec4 exposure{0.0F};
};
static_assert(sizeof(FrameUniforms) == 368, "FrameUniforms follows bindings.wgsl's Frame");
// Bytes between two views' FrameUniforms: a multiple of the dynamic offset alignment.
constexpr uint64_t kViewStride = 2 * gfx::kUniformStride;
static_assert(sizeof(FrameUniforms) <= kViewStride);

// One point or spot light, laid out as bindings.wgsl's PointLight.
struct PointLightData {
	glm::vec4 position_range;
	glm::vec4 color;
	glm::vec4 falloff;
	glm::vec4 cone;
	glm::uvec4 shadow{0U};
};
static_assert(sizeof(PointLightData) == 80);

// One shadow map, laid out as bindings.wgsl's ShadowMap.
struct ShadowMapData {
	glm::mat4 view_proj;
	float texel;
	float depth;
	glm::vec2 padding{0.0F};
	glm::vec4 tile{0.0F};
};
static_assert(sizeof(ShadowMapData) == 96);

constexpr uint32_t kNoGroup = UINT32_MAX; // a material DrawGroupOf hasn't looked up this Frame
constexpr uint32_t kNoInstance = UINT32_MAX; // a DrawItem no view has drawn yet this Frame

constexpr uint64_t kInitialLineVertices = 256;

wgpu::Buffer MakeBuffer(const wgpu::Device& device, const uint64_t size, const wgpu::BufferUsage usage) {
	const wgpu::BufferDescriptor descriptor{.usage = usage | wgpu::BufferUsage::CopyDst, .size = size};
	return device.CreateBuffer(&descriptor);
}

template<typename T>
wgpu::Buffer MakeVertexBuffer(const gfx::Gpu& gpu, const std::vector<T>& data, const wgpu::BufferUsage usage) {
	const wgpu::Buffer buffer = MakeBuffer(gpu.device, data.size() * sizeof(T), usage);
	gpu.queue.WriteBuffer(buffer, 0, data.data(), data.size() * sizeof(T));
	return buffer;
}

// A 1x1 texture of `kind`, for a pass binding whose pass hasn't come yet.
wgpu::Texture MakeDummy(const wgpu::Device& device, const gfx::EngineTextureKind kind) {
	wgpu::TextureDescriptor descriptor;
	descriptor.usage = wgpu::TextureUsage::TextureBinding;
	descriptor.size = {.width = 1, .height = 1};
	descriptor.format = wgpu::TextureFormat::RGBA8Unorm;
	switch (kind) {
	case gfx::EngineTextureKind::DepthArray:
	case gfx::EngineTextureKind::Depth: descriptor.format = wgpu::TextureFormat::Depth32Float; break;
	case gfx::EngineTextureKind::Cube: descriptor.size.depthOrArrayLayers = 6; break;
	case gfx::EngineTextureKind::Color3D: descriptor.dimension = wgpu::TextureDimension::e3D; break;
	case gfx::EngineTextureKind::Color2D: break;
	}
	return device.CreateTexture(&descriptor);
}

// `texture` as the pass group binds an engine texture of `kind`.
wgpu::TextureView EngineTextureView(const wgpu::Texture& texture, const gfx::EngineTextureKind kind) {
	wgpu::TextureViewDescriptor descriptor;
	switch (kind) {
	case gfx::EngineTextureKind::DepthArray: descriptor.dimension = wgpu::TextureViewDimension::e2DArray; break;
	case gfx::EngineTextureKind::Cube: descriptor.dimension = wgpu::TextureViewDimension::Cube; break;
	case gfx::EngineTextureKind::Color3D: descriptor.dimension = wgpu::TextureViewDimension::e3D; break;
	case gfx::EngineTextureKind::Depth:
	case gfx::EngineTextureKind::Color2D: descriptor.dimension = wgpu::TextureViewDimension::e2D; break;
	}
	return texture.CreateView(&descriptor);
}

// The BRDF table (brdf_table.hpp) as a texture.
wgpu::Texture MakeBrdfTexture(const gfx::Gpu& gpu) {
	const wgpu::TextureDescriptor descriptor{
		.label = "brdf table",
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = {.width = kBrdfTableSize, .height = kBrdfTableSize},
		.format = wgpu::TextureFormat::RG16Float,
	};
	const wgpu::Texture texture = gpu.device.CreateTexture(&descriptor);
	std::vector<uint32_t> texels;
	for (const glm::vec2 entry : MakeBrdfTable()) {
		texels.push_back(glm::packHalf2x16(entry));
	}
	const wgpu::TexelCopyTextureInfo destination{.texture = texture};
	const wgpu::TexelCopyBufferLayout layout{
		.bytesPerRow = kBrdfTableSize * sizeof(uint32_t),
		.rowsPerImage = kBrdfTableSize,
	};
	gpu.queue.WriteTexture(&destination, texels.data(), texels.size() * sizeof(uint32_t), &layout, &descriptor.size);
	return texture;
}

wgpu::BindGroupEntry BufferEntry(const uint32_t binding, const wgpu::Buffer& buffer, const uint64_t size) {
	return {.binding = binding, .buffer = buffer, .size = size};
}

wgpu::BindGroupEntry ViewEntry(const uint32_t binding, const wgpu::TextureView& view) {
	return {.binding = binding, .textureView = view};
}

wgpu::BindGroupEntry SamplerEntry(const uint32_t binding, const wgpu::Sampler& sampler) {
	return {.binding = binding, .sampler = sampler};
}

wgpu::BindGroup MakeGroup(
	const wgpu::Device& device,
	const wgpu::BindGroupLayout& layout,
	const std::vector<wgpu::BindGroupEntry>& entries
) {
	const wgpu::BindGroupDescriptor descriptor{
		.layout = layout,
		.entryCount = entries.size(),
		.entries = entries.data(),
	};
	return device.CreateBindGroup(&descriptor);
}

// The smallest power of two at least `needed` (and at least `floor`), so a growing buffer is remade rarely.
uint64_t GrownSize(const uint64_t needed, const uint64_t floor) { return std::bit_ceil(std::max(needed, floor)); }

constexpr uint32_t kOutputVertices = 3; // the output step's one triangle

// The output step's uniforms, laid out as output.wgsl's Output.
struct OutputUniforms {
	float exposure{1.0F};
	float desaturation{0.0F};
	uint32_t false_color{0};
	float bloom{0.0F};
};
static_assert(sizeof(OutputUniforms) == 16, "OutputUniforms follows output.wgsl's Output");

// The skinning pass's per-model block, laid out as skinning.wgsl's Skin.
struct SkinUniforms {
	uint32_t vertex_count{0};
	uint32_t joint_offset{0};
	uint32_t joint_count{0};
	uint32_t out_base{0};
};
static_assert(sizeof(SkinUniforms) == 16, "SkinUniforms follows skinning.wgsl's Skin");

constexpr uint64_t kPosedVertexBytes = sizeof(glm::vec3) * 2; // a posed position and normal
constexpr auto kFloatsPerPosedVertex = static_cast<uint32_t>(kPosedVertexBytes / sizeof(float));
constexpr uint32_t kSkinWorkgroupSize = 64; // skinning.wgsl's kWorkgroupSize
constexpr uint32_t kSkinningBindings = 8;   // skinning.wgsl's group: the Skin block, 6 read-only buffers, the pool
// Room for this many joint matrices and dispatches before their buffers first grow (each growth doubles).
constexpr uint64_t kInitialJoints = 64;
constexpr uint64_t kInitialSkinJobs = 4;

// The PBR maps' places in a material group's textures.
constexpr size_t kAlbedoIndex = 0;
constexpr size_t kNormalIndex = 1;
constexpr size_t kEmissiveIndex = 3;

bool HasPbrMaps(const gfx::ManifestEntry* entry) { return entry == nullptr || entry->pbr_maps; }

// How a material group's texture `index` (in binding order) of surface shader `entry` is read: the albedo and emissive
// maps hold color, the normal and ORM maps data, and what a shader's own hold isn't known.
TexelRead TexelReadOf(const gfx::ManifestEntry* entry, const size_t index) {
	const bool color = HasPbrMaps(entry) && (index == kAlbedoIndex || index == kEmissiveIndex);
	return color ? TexelRead::Color : TexelRead::Stored;
}

} // namespace

WebGpuRenderer::WebGpuRenderer(gfx::Gpu gpu, gfx::Surface& surface, const std::filesystem::path& asset_dir) :
		gpu_(std::move(gpu)), surface_(surface)
#ifdef ENGINE_DEBUG_UI
		,
		debug_ui_(gpu_.device, surface.Format())
#endif
		,
		canvas_(gpu_, surface.Format(), asset_dir / gfx::kEngineShaderDir), timer_(gpu_),
		layouts_(gfx::MakeSurfaceLayouts(gpu_.device)), samplers_(gpu_.device),
		environment_(gpu_, asset_dir / gfx::kEngineShaderDir),
		sky_(gpu_, asset_dir / gfx::kEngineShaderDir, environment_.Cube()),
		bloom_(gpu_, asset_dir / gfx::kEngineShaderDir), shadowClear_(gpu_, asset_dir / gfx::kEngineShaderDir)
#ifdef ENGINE_DEBUG_UI
		,
		atlasView_(gpu_, asset_dir / gfx::kEngineShaderDir)
#endif
{
	if (timer_.Supported()) {
		stats_.gpu_timing = gfx::GpuTimer::Coarse() ? GpuTiming::Coarse : GpuTiming::Precise;
	}
	const std::filesystem::path shader_dir = asset_dir / gfx::kEngineShaderDir;
	pipelines_ = std::make_unique<SurfacePipelines>(gpu_, layouts_, shader_dir);

	constexpr auto kVertex = wgpu::BufferUsage::Vertex;
	for (int i = 0; i < kUnitShapeCount; ++i) {
		const ShapeMesh mesh = MakeUnitShape(static_cast<UnitShape>(i));
		ShapeBuffers& buffers = shapes_[static_cast<size_t>(i)];
		buffers.streams[0] = MakeVertexBuffer(gpu_, mesh.positions, kVertex);
		buffers.streams[1] = MakeVertexBuffer(gpu_, mesh.normals, kVertex);
		buffers.streams[2] = MakeVertexBuffer(gpu_, mesh.uvs, kVertex);
		buffers.streams[3] = MakeVertexBuffer(gpu_, std::vector<uint32_t>(mesh.positions.size(), 0xFFFFFFFFU), kVertex);
		buffers.streams[4] = MakeVertexBuffer(gpu_, std::vector<uint64_t>(mesh.positions.size(), 0), kVertex); // none
		buffers.indices = MakeVertexBuffer(gpu_, mesh.indices, wgpu::BufferUsage::Index);
		buffers.index_count = static_cast<uint32_t>(mesh.indices.size());
	}

	const wgpu::TextureDescriptor white{
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = {.width = 1, .height = 1},
		.format = wgpu::TextureFormat::RGBA8Unorm,
	};
	const wgpu::Texture white_texture = gpu_.device.CreateTexture(&white);
	constexpr uint8_t kWhite[4] = {255, 255, 255, 255};
	const wgpu::TexelCopyTextureInfo destination{.texture = white_texture};
	const wgpu::TexelCopyBufferLayout layout{.bytesPerRow = 4, .rowsPerImage = 1};
	gpu_.queue.WriteTexture(&destination, kWhite, sizeof(kWhite), &layout, &white.size);
	white_ = white_texture.CreateView();
	dummies_.push_back(white_texture);

	// Half floats, since no 8-bit value unpacks to exactly 0: (0.5, 0.5, 1) is straight up.
	const wgpu::TextureDescriptor flat{
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = {.width = 1, .height = 1},
		.format = wgpu::TextureFormat::RGBA16Float,
	};
	const wgpu::Texture flat_texture = gpu_.device.CreateTexture(&flat);
	const uint64_t up = glm::packHalf4x16({0.5F, 0.5F, 1.0F, 1.0F});
	const wgpu::TexelCopyTextureInfo flat_destination{.texture = flat_texture};
	const wgpu::TexelCopyBufferLayout flat_layout{.bytesPerRow = sizeof(up), .rowsPerImage = 1};
	gpu_.queue.WriteTexture(&flat_destination, &up, sizeof(up), &flat_layout, &flat.size);
	flatNormal_ = flat_texture.CreateView();
	dummies_.push_back(flat_texture);

	constexpr auto kStorage = wgpu::BufferUsage::Storage;
	lightBuffer_ = MakeBuffer(gpu_.device, sizeof(PointLightData) * kMaxVisibleLights, kStorage);
	clusterBuffer_ = MakeBuffer(gpu_.device, sizeof(glm::uvec2) * kClusterCount, kStorage);
	indexBuffer_ = MakeBuffer(gpu_.device, sizeof(uint32_t) * kClusterCount * kMaxLightsPerCluster, kStorage);
	shadowBuffer_ = MakeBuffer(gpu_.device, sizeof(ShadowMapData), kStorage);

	std::vector<wgpu::BindGroupEntry>& pass = passEntries_;
	for (uint32_t i = 0; i < gfx::pass_binding::kTextureCount; ++i) {
		const gfx::EngineTextureKind kind = gfx::kEngineTextures[i];
		dummies_.push_back(MakeDummy(gpu_.device, kind));
		pass.push_back(ViewEntry(i, EngineTextureView(dummies_.back(), kind)));
	}
	pass[gfx::pass_binding::kEnvironmentSpecular].textureView =
		EngineTextureView(environment_.Cube(), gfx::EngineTextureKind::Cube);
	pass[gfx::pass_binding::kEnvironmentBrdf].textureView = MakeBrdfTexture(gpu_).CreateView();
	const wgpu::SamplerDescriptor trilinear{
		.magFilter = wgpu::FilterMode::Linear,
		.minFilter = wgpu::FilterMode::Linear,
		.mipmapFilter = wgpu::MipmapFilterMode::Linear,
	};
	pass.push_back(SamplerEntry(gfx::pass_binding::kSampler, gpu_.device.CreateSampler(&trilinear)));
	wgpu::SamplerDescriptor shadow;
	shadow.compare = wgpu::CompareFunction::Greater; // reversed-Z
	shadow.magFilter = wgpu::FilterMode::Linear;     // blends the comparisons of 4 texels
	shadow.minFilter = wgpu::FilterMode::Linear;
	pass.push_back(SamplerEntry(gfx::pass_binding::kShadowSampler, gpu_.device.CreateSampler(&shadow)));
	pass.push_back(BufferEntry(gfx::pass_binding::kPointLights, lightBuffer_, lightBuffer_.GetSize()));
	pass.push_back(BufferEntry(gfx::pass_binding::kClusters, clusterBuffer_, clusterBuffer_.GetSize()));
	pass.push_back(BufferEntry(gfx::pass_binding::kClusterLights, indexBuffer_, indexBuffer_.GetSize()));
	pass.push_back(BufferEntry(gfx::pass_binding::kShadowMaps, shadowBuffer_, shadowBuffer_.GetSize()));
	passGroup_ = MakeGroup(gpu_.device, layouts_.pass, pass);
	depthPassGroup_ = passGroup_;

	BuildOutputPipeline(shader_dir);
	BuildLinesShader(shader_dir);
	BuildSkinning(shader_dir);
}

WebGpuRenderer::~WebGpuRenderer() = default;

void WebGpuRenderer::BuildLinesShader(const std::filesystem::path& shader_dir) {
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &layouts_.frame};
	linesLayout_ = gpu_.device.CreatePipelineLayout(&layout);

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kLinesShaderFile); !loaded) {
		spdlog::error("[render] {}; no 3D lines show", loaded.error());
		return;
	}
	linesShader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kLinesShaderFile);
}

const gfx::PipelineBuild* WebGpuRenderer::LinesPipeline() {
	if (linesShader_ == nullptr || linesShader_->Poll(gpu_.instance) == gfx::BuildState::Failed) return nullptr;
	auto [it, added] = linesPipelines_.try_emplace(samples_);
	if (added) {
		const wgpu::VertexAttribute attributes[2] = {
			{.format = wgpu::VertexFormat::Float32x3, .offset = 0, .shaderLocation = 0},
			{.format = wgpu::VertexFormat::Unorm8x4, .offset = offsetof(LineVertex, color), .shaderLocation = 1},
		};
		const wgpu::VertexBufferLayout buffer{
			.arrayStride = sizeof(LineVertex),
			.attributeCount = 2,
			.attributes = attributes,
		};
		// Blended, so a line's alpha shows; an opaque line just covers.
		const wgpu::BlendState blend = gfx::AlphaBlend();
		const wgpu::ColorTargetState target{.format = gfx::kColorFormat, .blend = &blend};
		const wgpu::FragmentState fragment{
			.module = linesShader_->Module(),
			.entryPoint = "fs_main",
			.targetCount = 1,
			.targets = &target,
		};
		wgpu::DepthStencilState depth;
		depth.format = gfx::kDepthFormat;
		depth.depthWriteEnabled = wgpu::OptionalBool::True;
		depth.depthCompare = wgpu::CompareFunction::Greater;

		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = "lines";
		descriptor.layout = linesLayout_;
		descriptor.vertex.module = linesShader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.vertex.bufferCount = 1;
		descriptor.vertex.buffers = &buffer;
		descriptor.primitive.topology = wgpu::PrimitiveTopology::LineList;
		descriptor.depthStencil = &depth;
		descriptor.multisample.count = samples_;
		descriptor.fragment = &fragment;
		it->second = gfx::PipelineBuild(gpu_, descriptor, "lines");
	}
	it->second.Poll(gpu_.instance);
	return it->second.Usable() ? &it->second : nullptr;
}

void WebGpuRenderer::BuildSkinning(const std::filesystem::path& shader_dir) {
	std::array<wgpu::BindGroupLayoutEntry, kSkinningBindings> entries{};
	for (uint32_t i = 0; i < kSkinningBindings; ++i) {
		entries[i].binding = i;
		entries[i].visibility = wgpu::ShaderStage::Compute;
		entries[i].buffer.type = wgpu::BufferBindingType::ReadOnlyStorage;
	}
	entries[0].buffer.type = wgpu::BufferBindingType::Uniform;
	entries[0].buffer.hasDynamicOffset = true;
	entries[0].buffer.minBindingSize = sizeof(SkinUniforms);
	entries[kSkinningBindings - 1].buffer.type = wgpu::BufferBindingType::Storage;
	const wgpu::BindGroupLayoutDescriptor group{.entryCount = entries.size(), .entries = entries.data()};
	skinningLayout_ = gpu_.device.CreateBindGroupLayout(&group);
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &skinningLayout_};
	skinningPipelineLayout_ = gpu_.device.CreatePipelineLayout(&layout);

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kSkinningShaderFile); !loaded) {
		spdlog::error("[render] {}; skinned models stand in their bind pose", loaded.error());
		skinning_ = SkinningState::Failed;
		return;
	}
	skinningShader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kSkinningShaderFile);
}

void WebGpuRenderer::UpdateSkinningState() {
	if (skinning_ != SkinningState::Pending) return;
	switch (skinningShader_->Poll(gpu_.instance)) {
	case gfx::BuildState::Pending: return;
	case gfx::BuildState::Failed:
		spdlog::error("[render] {} failed; skinned models stand in their bind pose", gfx::kSkinningShaderFile);
		skinning_ = SkinningState::Failed;
		return;
	case gfx::BuildState::Ready: break;
	}
	if (!skinningPipeline_) {
		wgpu::ComputePipelineDescriptor descriptor;
		descriptor.label = "skinning";
		descriptor.layout = skinningPipelineLayout_;
		descriptor.compute.module = skinningShader_->Module();
		descriptor.compute.entryPoint = "cs_main";
		skinningPipeline_.emplace(gpu_, descriptor, "skinning");
	}
	const gfx::BuildState state = skinningPipeline_->Poll(gpu_.instance);
	if (state == gfx::BuildState::Pending) return;
	skinning_ = state == gfx::BuildState::Ready ? SkinningState::Ready : SkinningState::Failed;
}

const wgpu::BindGroup& WebGpuRenderer::SkinGroup(const flecs::entity_t mesh, const GpuMesh& gpu_mesh) {
	auto [it, added] = skinGroups_.try_emplace(mesh);
	if (added) {
		const GpuSkin& skin = *gpu_mesh.skin;
		const auto whole = [](const uint32_t binding, const wgpu::Buffer& buffer) {
			return BufferEntry(binding, buffer, buffer.GetSize());
		};
		it->second = MakeGroup(
			gpu_.device,
			skinningLayout_,
			{
				BufferEntry(0, skinParamsBuffer_, sizeof(SkinUniforms)),
				whole(1, gpu_mesh.streams[0]),
				whole(2, gpu_mesh.streams[1]),
				whole(3, skin.joints),
				whole(4, skin.weights),
				whole(5, skin.inverse_binds),
				whole(6, paletteBuffer_),
				whole(7, posedBuffer_),
			}
		);
	}
	return it->second;
}

void WebGpuRenderer::PrepareSkins(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::PrepareSkins"};
	UpdateSkinningState();
	skinJobs_.clear();
	if (skinning_ == SkinningState::Failed) return;
	skinRegions_.Sync(
		frame.skins,
		[&](const flecs::entity_t mesh) -> uint32_t {
			const GpuMesh* gpu_mesh = meshes_.Find(mesh);
			return gpu_mesh != nullptr && gpu_mesh->skin ? gpu_mesh->skin->vertex_count : 0;
		},
		skinJobs_
	);
	const uint64_t pool = uint64_t{skinRegions_.Capacity()} * kPosedVertexBytes;
	if (pool > 0 && (!posedBuffer_ || posedBuffer_.GetSize() < pool)) {
		// Only after the regions grew, which poses every one again into the new buffer.
		posedBuffer_ = MakeBuffer(gpu_.device, pool, wgpu::BufferUsage::Vertex | wgpu::BufferUsage::Storage);
		skinGroups_.clear();
	}
	if (skinning_ == SkinningState::Pending) {
		skinRegions_.Invalidate(); // posed once the shader is ready
		skinJobs_.clear();
		return;
	}
	stats_.skins_posed = static_cast<int>(skinJobs_.size());
	if (skinJobs_.empty()) return;

	const uint64_t palette = frame.joint_matrices.size() * sizeof(JointMatrix);
	if (!paletteBuffer_ || paletteBuffer_.GetSize() < palette) {
		paletteBuffer_ = MakeBuffer(
			gpu_.device,
			GrownSize(palette, kInitialJoints * sizeof(JointMatrix)),
			wgpu::BufferUsage::Storage
		);
		skinGroups_.clear();
	}
	gpu_.queue.WriteBuffer(paletteBuffer_, 0, frame.joint_matrices.data(), palette);

	const uint64_t params = skinJobs_.size() * gfx::kUniformStride;
	if (!skinParamsBuffer_ || skinParamsBuffer_.GetSize() < params) {
		skinParamsBuffer_ = MakeBuffer(
			gpu_.device,
			GrownSize(params, kInitialSkinJobs * gfx::kUniformStride),
			wgpu::BufferUsage::Uniform
		);
		skinGroups_.clear();
	}
	uniformData_.assign(params, 0);
	for (size_t i = 0; i < skinJobs_.size(); ++i) {
		const SkinJob& job = skinJobs_[i];
		const SkinPose& skin = frame.skins[job.skin];
		const GpuSkin& gpu_skin = *meshes_.Find(skin.mesh)->skin; // Sync gave a region only to an uploaded skin
		const SkinUniforms uniforms{
			.vertex_count = job.region.vertex_count,
			.joint_offset = skin.joint_offset,
			.joint_count = std::min(skin.joint_count, gpu_skin.joint_count),
			.out_base = job.region.first_vertex * kFloatsPerPosedVertex,
		};
		std::memcpy(uniformData_.data() + i * gfx::kUniformStride, &uniforms, sizeof(uniforms));
	}
	gpu_.queue.WriteBuffer(skinParamsBuffer_, 0, uniformData_.data(), uniformData_.size());
}

void WebGpuRenderer::EncodeSkinning(const RenderFrame& frame, const wgpu::CommandEncoder& encoder) {
	if (skinJobs_.empty()) return;
	const wgpu::ComputePassDescriptor descriptor{.label = "skinning", .timestampWrites = timer_.TimePass("skinning")};
	const wgpu::ComputePassEncoder pass = encoder.BeginComputePass(&descriptor);
	pass.SetPipeline(skinningPipeline_->ComputePipeline());
	for (size_t i = 0; i < skinJobs_.size(); ++i) {
		const SkinJob& job = skinJobs_[i];
		const flecs::entity_t mesh = frame.skins[job.skin].mesh;
		const auto offset = static_cast<uint32_t>(i * gfx::kUniformStride);
		pass.SetBindGroup(0, SkinGroup(mesh, *meshes_.Find(mesh)), 1, &offset);
		pass.DispatchWorkgroups((job.region.vertex_count + kSkinWorkgroupSize - 1) / kSkinWorkgroupSize);
	}
	pass.End();
}

SkinRegion WebGpuRenderer::PosedRegionOf(const RenderFrame& frame, const DrawItem& item) const {
	if (skinning_ == SkinningState::Failed || item.extra >= frame.skins.size()) return {};
	const SkinRegion* region = skinRegions_.Find(frame.skins[item.extra].entity);
	return region != nullptr ? *region : SkinRegion{};
}

void WebGpuRenderer::BuildOutputPipeline(const std::filesystem::path& shader_dir) {
	for (OutputStep* step : {&singleOutput_, &msaaOutput_}) {
		wgpu::BindGroupLayoutEntry entries[2];
		entries[0].binding = 0;
		entries[0].visibility = wgpu::ShaderStage::Fragment;
		entries[0].texture.sampleType = wgpu::TextureSampleType::UnfilterableFloat;
		entries[0].texture.multisampled = step == &msaaOutput_;
		entries[1].binding = 1;
		entries[1].visibility = wgpu::ShaderStage::Fragment;
		entries[1].buffer.type = wgpu::BufferBindingType::Uniform;
		entries[1].buffer.minBindingSize = sizeof(OutputUniforms);
		const wgpu::BindGroupLayoutDescriptor group{.entryCount = 2, .entries = entries};
		step->group_layout = gpu_.device.CreateBindGroupLayout(&group);
		const std::array groups{step->group_layout, bloom_.GroupLayout()};
		const wgpu::PipelineLayoutDescriptor layout{
			.bindGroupLayoutCount = groups.size(),
			.bindGroupLayouts = groups.data(),
		};
		step->layout = gpu_.device.CreatePipelineLayout(&layout);
	}
	outputBuffer_ = MakeBuffer(gpu_.device, sizeof(OutputUniforms), wgpu::BufferUsage::Uniform);

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / gfx::kOutputShaderFile); !loaded) {
		spdlog::error("[render] {}; nothing 3D shows", loaded.error());
		return;
	}
	outputShader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, gfx::kOutputShaderFile);
}

gfx::BuildState WebGpuRenderer::PollOutput(OutputStep& step) {
	if (outputShader_ == nullptr) return gfx::BuildState::Failed;
	if (const auto state = outputShader_->Poll(gpu_.instance); state != gfx::BuildState::Ready) return state;
	if (!step.pipeline) {
		const wgpu::ColorTargetState target{.format = surface_.Format()};
		const wgpu::FragmentState fragment{
			.module = outputShader_->Module(),
			.entryPoint = &step == &msaaOutput_ ? "fs_samples" : "fs_main",
			.targetCount = 1,
			.targets = &target,
		};
		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = "output";
		descriptor.layout = step.layout;
		descriptor.vertex.module = outputShader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.fragment = &fragment;
		step.pipeline.emplace(gpu_, descriptor, "output");
	}
	return step.pipeline->Poll(gpu_.instance);
}

bool WebGpuRenderer::ForceDeviceLoss() {
	if (lostOnPurpose_ || DeviceLost()) {
		return false;
	}
	lostOnPurpose_ = true;
	gfx::ForceDeviceLoss(gpu_);
	return true;
}

bool WebGpuRenderer::Compiling() {
	UpdateSkinningState();
	if (skinning_ == SkinningState::Pending || canvas_.Compiling() || environment_.Compiling() || bloom_.Compiling()) {
		return true;
	}
	// Both, so changing the sample count later leaves no Frame without its 3D view.
	const bool single = PollOutput(singleOutput_) == gfx::BuildState::Pending;
	const bool msaa = PollOutput(msaaOutput_) == gfx::BuildState::Pending;
	return single || msaa;
}

void WebGpuRenderer::SyncAssets(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::SyncAssets"};
	const auto image_of = [](const FrameAsset& asset) -> const assets::ImageData& {
		return *static_cast<const assets::ImageData*>(asset.data);
	};
	bool changed = false;
	textures_.Sync(
		frame.assets,
		assets::AssetType::Texture,
		[&](const FrameAsset& asset) {
			changed = true;
			return DescribeImage(image_of(asset));
		},
		[&](const FrameAsset& asset, GpuTexture& texture) {
			changed = true;
			UpdateImage(gpu_, texture, image_of(asset));
		},
		[&](const GpuTexture&) { changed = true; },
		[&](const FrameAsset& asset, const GpuTexture& texture) {
			const assets::ImageData& image = image_of(asset);
			return texture.sampler != image.sampler || texture.width != image.width || texture.height != image.height;
		}
	);
	// Uploads what this Frame reads of an image it hasn't read that way before.
	const auto read = [&](const flecs::entity_t id, const TexelRead as) {
		GpuTexture* texture = id != 0 ? textures_.Find(id) : nullptr;
		if (texture == nullptr || texture->View(as) || texture->warned) return;
		const FrameAsset& asset = *std::ranges::find(frame.assets, id, &FrameAsset::id);
		if (texture->has_pixels) {
			UploadImage(gpu_, *texture, image_of(asset), as);
		}
		else if (!image_of(asset).light.empty()) {
			texture->warned = true;
			spdlog::error(
				"[render] '{}' is an .hdr, which only an environment can use; what draws with it is untextured",
				asset.path != nullptr ? *asset.path : "(runtime image)"
			);
		}
	};
	for (const RenderMaterial& material : frame.materials) {
		read(material.albedo, TexelRead::Color);
		read(material.normal_map, TexelRead::Stored);
		read(material.orm_map, TexelRead::Stored);
		read(material.emissive_map, TexelRead::Color);
		if (material.surface_shader == 0) continue;
		for (const flecs::entity_t own : material.textures) {
			read(own, TexelRead::Stored);
		}
	}
	for (const ui::UIDrawCommand& command : frame.canvas) {
		read(command.texture, TexelRead::Stored);
	}
	const auto image = std::ranges::find(frame.assets, frame.environment.image, &FrameAsset::id);
	environment_.Sync(frame.environment, image != frame.assets.end() ? &image_of(*image) : nullptr);
	// A material's group holds its textures' views and its shader's layout, so one whose texture moved or left, or whose
	// shader changed, is rebuilt when next drawn.
	if (pipelines_->Sync(frame.assets)) {
		changed = true;
		tracker_.InvalidateAll(); // it doesn't compare shaders
	}
	if (changed) {
		materialGroups_.clear();
		canvas_.ForgetTextures();
	}
	canvas_.SyncFonts(frame.assets);
	// A runtime mesh's new version is uploaded afresh; a model file's never changes while its Asset lives.
	meshes_.Sync(
		frame.assets,
		assets::AssetType::Mesh,
		[&](const FrameAsset& asset) {
			skinGroups_.clear(); // a skin group holds its mesh's buffers
			return UploadMesh(gpu_, asset);
		},
		[&](const FrameAsset& asset, GpuMesh& mesh) {
			skinGroups_.clear();
			mesh = UploadMesh(gpu_, asset);
		},
		[&](const GpuMesh&) { skinGroups_.clear(); }
	);
}

void WebGpuRenderer::ResizeTargets(
	const uint32_t width,
	const uint32_t height,
	const uint32_t samples,
	const bool prepass
) {
	if (width == width_ && height == height_ && samples == samples_ && prepass == depthReadable_ && colorView_) return;
	if (samples != samples_ && samples_ != 0) {
		spdlog::info("[render] MSAA {} -> {} samples: targets rebuilt", samples_, samples);
	}
	width_ = width;
	height_ = height;
	samples_ = samples;
	depthReadable_ = prepass;
	const wgpu::Extent3D size{.width = width, .height = height};
	const wgpu::TextureDescriptor color{
		.label = "color",
		.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
		.size = size,
		.format = gfx::kColorFormat,
		.sampleCount = samples,
	};
	colorView_ = gpu_.device.CreateTexture(&color).CreateView();
	const wgpu::TextureDescriptor depth{
		.label = "depth",
		// A prepass's depth is there for later passes to read before the scene is shaded.
		.usage = prepass ? wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding
						 : wgpu::TextureUsage::RenderAttachment,
		.size = size,
		.format = gfx::kDepthFormat,
		.sampleCount = samples,
	};
	depthView_ = gpu_.device.CreateTexture(&depth).CreateView();
	outputGroup_ = MakeGroup(
		gpu_.device,
		CurrentOutput().group_layout,
		{ViewEntry(0, colorView_), BufferEntry(1, outputBuffer_, sizeof(OutputUniforms))}
	);
}

void WebGpuRenderer::WarmUp(const RenderFrame& frame) {
	const bool shadows = AnyLightCasts(frame);
	const uint64_t assets = AssetListVersion(frame.assets);
	const bool prepass = frame.settings.depth_prepass;
	if (assets == warmedAssets_ && samples_ == warmedSamples_ && shadows == warmedShadows_ && prepass == warmedPrepass_)
		return;
	profiling::Zone _zone{"Renderer::WarmUp"};
	warmedAssets_ = assets;
	warmedSamples_ = samples_;
	warmedShadows_ = shadows;
	warmedPrepass_ = prepass;
	pipelines_->WarmUp(DeriveWarmUp(frame, samples_));
}

void WebGpuRenderer::WriteViews(const RenderFrame& frame, const View& view, const RenderLight& sun) {
	const uint64_t bytes = (1 + shadowViews_.size()) * kViewStride;
	if (!frameBuffer_ || frameBuffer_.GetSize() < bytes) {
		frameBuffer_ = MakeBuffer(gpu_.device, GrownSize(bytes, 0), wgpu::BufferUsage::Uniform);
		frameGroup_ = MakeGroup(gpu_.device, layouts_.frame, {BufferEntry(0, frameBuffer_, sizeof(FrameUniforms))});
	}
	const ViewEye eye = EyeOf(view);
	const auto [slice_scale, slice_bias] = SliceMapping();
	FrameUniforms uniforms{
		.view_proj = ReversedZProjection(view) * view.view,
		// Time stays 0 until the RenderFrame carries it, with the surface shaders that read it. DrawTracker then has to
		// take a cutout whose shader reads it as moved each Frame.
		.eye = glm::vec4(eye.position, 0.0F),
		.forward = glm::vec4(eye.forward, 0.0F),
		.viewport = {0.0F, 0.0F, static_cast<float>(width_), static_cast<float>(height_)},
		.sun_direction = glm::vec4(glm::normalize(sun.direction), 0.0F),
		.sun_color = glm::vec4(core::ToLinear(sun.color), sun.intensity),
		.environment = {frame.environment.intensity, 0.0F, 0.0F, 0.0F},
		.cluster_grid =
			{kClusterTilesX, kClusterTilesY, kClusterSlices, static_cast<uint32_t>(clusters_.lights.size())},
		.cluster_slice = {slice_scale, slice_bias, 0.0F, 0.0F},
		.shadow = {cascades_, frame.settings.color_cascades ? 1U : 0U, 0U, 0U},
		.exposure = {ExposureScale(frame.post_process.exposure), 0.0F, 0.0F, 0.0F},
	};
	std::ranges::transform(environment_.Diffuse(), uniforms.environment_diffuse.begin(), [](const glm::vec3 c) {
		return glm::vec4(c, 0.0F);
	});
	uniformData_.assign(bytes, 0);
	std::memcpy(uniformData_.data(), &uniforms, sizeof(uniforms));
	for (size_t i = 0; i < shadowViews_.size(); ++i) {
		uniforms.view_proj = shadowViews_[i].view_proj;
		std::memcpy(uniformData_.data() + (i + 1) * kViewStride, &uniforms, sizeof(uniforms));
	}
	gpu_.queue.WriteBuffer(frameBuffer_, 0, uniformData_.data(), bytes);
}

void WebGpuRenderer::PrepareShadowMaps(const RenderFrame& frame, const View& view, const RenderLight& sun) {
	shadowViews_ = SunShadowViews(frame, view, sun);
	cascades_ = static_cast<uint32_t>(shadowViews_.size());
	localShadows_ = LocalShadows(frame, view, atlas_);
	for (const LocalShadow& shadow : localShadows_) {
		shadowViews_.push_back(shadow.view);
	}
	if (shadowViews_.empty()) return; // the shaders skip the lookup

	bool rebind = false;
	if (const uint32_t size = frame.settings.shadow_map_size;
		cascades_ > 0 && (shadowLayers_.size() != cascades_ || shadowMapSize_ != size)) {
		rebind = true;
		shadowMapSize_ = size;
		const uint32_t layers = cascades_;
		const wgpu::TextureDescriptor descriptor{
			.label = "shadow cascades",
			.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
			.size = {.width = size, .height = size, .depthOrArrayLayers = layers},
			.format = gfx::kDepthFormat,
		};
		const wgpu::Texture cascades = gpu_.device.CreateTexture(&descriptor);
		shadowLayers_.clear();
		for (uint32_t layer = 0; layer < layers; ++layer) {
			const wgpu::TextureViewDescriptor one{
				.dimension = wgpu::TextureViewDimension::e2D,
				.baseArrayLayer = layer,
				.arrayLayerCount = 1,
			};
			shadowLayers_.push_back(cascades.CreateView(&one));
		}
		passEntries_[gfx::pass_binding::kShadowCascades] = ViewEntry(
			gfx::pass_binding::kShadowCascades,
			EngineTextureView(cascades, gfx::EngineTextureKind::DepthArray)
		);
	}
	if (const uint32_t size = frame.settings.shadow_atlas_size; !localShadows_.empty() && shadowAtlasSize_ != size) {
		rebind = true;
		shadowAtlasSize_ = size;
		const wgpu::TextureDescriptor descriptor{
			.label = "shadow atlas",
			.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
			.size = {.width = size, .height = size},
			.format = gfx::kDepthFormat,
		};
		shadowAtlas_ = gpu_.device.CreateTexture(&descriptor).CreateView();
		tileCache_.Clear();
		passEntries_[gfx::pass_binding::kShadowAtlas] = ViewEntry(gfx::pass_binding::kShadowAtlas, shadowAtlas_);
	}
	std::vector<ShadowMapData> maps;
	for (const ShadowView& map : shadowViews_) {
		maps.push_back({.view_proj = map.view_proj, .texel = map.texel, .depth = map.depth});
	}
	for (size_t i = 0; i < localShadows_.size(); ++i) {
		const AtlasTile& tile = localShadows_[i].tile;
		maps[cascades_ + i].tile = {tile.x, tile.y, tile.size, 0.0F};
	}
	if (const uint64_t bytes = maps.size() * sizeof(ShadowMapData); shadowBuffer_.GetSize() < bytes) {
		rebind = true;
		shadowBuffer_ = MakeBuffer(gpu_.device, GrownSize(bytes, 0), wgpu::BufferUsage::Storage);
		passEntries_[gfx::pass_binding::kShadowMaps] =
			BufferEntry(gfx::pass_binding::kShadowMaps, shadowBuffer_, shadowBuffer_.GetSize());
	}
	if (rebind) passGroup_ = MakeGroup(gpu_.device, layouts_.pass, passEntries_);
	gpu_.queue.WriteBuffer(shadowBuffer_, 0, maps.data(), maps.size() * sizeof(ShadowMapData));
}

void WebGpuRenderer::FindStaleTiles(const RenderFrame& frame) {
	// With no tile there is nothing to compare for. The atlas isn't drawn to either, so what the tracker saw last is
	// still what the tiles hold.
	if (localShadows_.empty()) return;
	profiling::Zone _zone{"Renderer::FindStaleTiles"};
	const auto start = std::chrono::steady_clock::now();
	if (!shadowClear_.Ready()) tileCache_.Clear(); // only the whole atlas can be cleared
	const DrawChanges& changes =
		tracker_.Diff(frame, [this](const flecs::entity_t shader) { return pipelines_->MovesVertices(shader); });
	staleTiles_ = tileCache_.Stale(localShadows_, frame, changes);
	stats_.shadow_tiles_drawn = static_cast<int>(staleTiles_.size());
	stats_.shadow_track_ms = MillisecondsSince(start);
}

void WebGpuRenderer::EncodeShadowMaps(const wgpu::CommandEncoder& encoder) {
	for (uint32_t i = 0; i < cascades_; ++i) {
		const wgpu::RenderPassDepthStencilAttachment depth{
			.view = shadowLayers_[i],
			.depthLoadOp = wgpu::LoadOp::Clear,
			.depthStoreOp = wgpu::StoreOp::Store,
			.depthClearValue = gfx::kDepthClear,
		};
		const wgpu::RenderPassDescriptor descriptor{
			.label = "sun shadows",
			.depthStencilAttachment = &depth,
			.timestampWrites = timer_.TimePass("sun shadows", i, cascades_),
		};
		const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
		DrawSurfaces(pass, shadowRuns_[i], shadowRuns_[i + 1], i + 1, depthPassGroup_);
		pass.End();
	}
	stats_.shadow_views = static_cast<int>(shadowViews_.size());
}

void WebGpuRenderer::EncodeShadowAtlas(const wgpu::CommandEncoder& encoder) {
	if (staleTiles_.empty()) return;
	const bool all = staleTiles_.size() == localShadows_.size();
	const wgpu::RenderPassDepthStencilAttachment depth{
		.view = shadowAtlas_,
		.depthLoadOp = all ? wgpu::LoadOp::Clear : wgpu::LoadOp::Load,
		.depthStoreOp = wgpu::StoreOp::Store,
		.depthClearValue = gfx::kDepthClear,
	};
	const wgpu::RenderPassDescriptor descriptor{
		.label = "shadow atlas",
		.depthStencilAttachment = &depth,
		.timestampWrites = timer_.TimePass("shadow atlas"),
	};
	const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
	for (uint32_t i = 0; i < staleTiles_.size(); ++i) {
		const auto [x, y, size] = localShadows_[staleTiles_[i]].tile;
		const auto side = static_cast<float>(size);
		pass.SetViewport(static_cast<float>(x), static_cast<float>(y), side, side, 0.0F, 1.0F);
		pass.SetScissorRect(x, y, size, size);
		if (!all) shadowClear_.Draw(pass);
		const uint32_t run = cascades_ + i;
		const uint32_t slot = cascades_ + staleTiles_[i] + 1;
		const int skipped = stats_.draws_skipped;
		DrawSurfaces(pass, shadowRuns_[run], shadowRuns_[run + 1], slot, depthPassGroup_);
		if (stats_.draws_skipped != skipped) tileWhole_[i] = false;
	}
	pass.End();
}

void WebGpuRenderer::EncodeDepthPrepass(const wgpu::CommandEncoder& encoder) {
	const wgpu::RenderPassDepthStencilAttachment depth{
		.view = depthView_,
		.depthLoadOp = wgpu::LoadOp::Clear,
		.depthStoreOp = wgpu::StoreOp::Store,
		.depthClearValue = gfx::kDepthClear,
	};
	const wgpu::RenderPassDescriptor descriptor{
		.label = "depth prepass",
		.depthStencilAttachment = &depth,
		.timestampWrites = timer_.TimePass("depth prepass"),
	};
	const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
	DrawSurfaces(pass, 0, opaqueRuns_, 0, passGroup_, true);
	pass.End();
}

void WebGpuRenderer::WriteLights() {
	if (clusters_.lights.empty()) return; // the shaders skip the lookup
	std::vector<PointLightData> lights;
	lights.reserve(clusters_.lights.size());
	for (const RenderLight& light : clusters_.lights) {
		const ConeFade fade = light.kind == LightKind::Spot ? ConeFadeOf(light.cone) : ConeFade{};
		const auto tile = std::ranges::find(localShadows_, light.Key(), &LocalShadow::light);
		const auto tiles = static_cast<uint32_t>(std::ranges::count(localShadows_, light.Key(), &LocalShadow::light));
		lights.push_back({
			.position_range = glm::vec4(light.position, light.range),
			.color = glm::vec4(core::ToLinear(light.color), light.intensity),
			.falloff = glm::vec4(light.attenuation, fade.offset),
			.cone = glm::vec4(light.direction, fade.scale),
			.shadow = {cascades_ + static_cast<uint32_t>(tile - localShadows_.begin()), tiles, 0U, 0U},
		});
	}
	gpu_.queue.WriteBuffer(lightBuffer_, 0, lights.data(), lights.size() * sizeof(PointLightData));
	static_assert(sizeof(ClusterRange) == sizeof(glm::uvec2), "ClusterRange is the shader's vec2u");
	gpu_.queue
		.WriteBuffer(clusterBuffer_, 0, clusters_.clusters.data(), clusters_.clusters.size() * sizeof(ClusterRange));
	if (clusters_.indices.empty()) return;
	indexData_.assign(clusters_.indices.begin(), clusters_.indices.end());
	gpu_.queue.WriteBuffer(indexBuffer_, 0, indexData_.data(), indexData_.size() * sizeof(uint32_t));
}

void WebGpuRenderer::WriteMaterials(const RenderFrame& frame) {
	const uint64_t needed = std::max<uint64_t>(drawMaterials_.size(), 1) * sizeof(MaterialBlock);
	if (!materialBuffer_ || materialBuffer_.GetSize() < needed) {
		materialBuffer_ = MakeBuffer(
			gpu_.device,
			GrownSize(needed, kInitialMaterials * sizeof(MaterialBlock)),
			wgpu::BufferUsage::Storage
		);
		materialGroups_.clear();
	}
	uniformData_.assign(needed, 0);
	for (size_t i = 0; i < drawMaterials_.size(); ++i) {
		const RenderMaterial& material = drawMaterials_[i];
		const MaterialBlock block =
			PackMaterialBlock(material, pipelines_->EntryOf(material.surface_shader), frame.surface_params);
		std::memcpy(uniformData_.data() + i * sizeof(MaterialBlock), block.data(), block.size());
	}
	gpu_.queue.WriteBuffer(materialBuffer_, 0, uniformData_.data(), uniformData_.size());
}

uint32_t WebGpuRenderer::DrawMaterialOf(const RenderFrame& frame, const DrawItem& item) {
	if (item.part_material >= frame.materials.size()) return item.material;
	const auto [it, added] = mergedMaterials_.try_emplace({item.material, item.part_material});
	if (added) {
		drawMaterials_.push_back(DrawnMaterial(frame, item));
		it->second = static_cast<uint32_t>(drawMaterials_.size() - 1);
	}
	return it->second;
}

WebGpuRenderer::MaterialGroupKey WebGpuRenderer::GroupKeyOf(const RenderMaterial& drawn) {
	const gfx::ManifestEntry* entry = pipelines_->EntryOf(drawn.surface_shader);
	// The textures the group binds, in binding order: the PBR maps, then the shader's own.
	MaterialGroupKey key{};
	std::vector<flecs::entity_t>& textures = groupTextures_;
	textures.clear();
	if (HasPbrMaps(entry)) {
		textures.assign({drawn.albedo, drawn.normal_map, drawn.orm_map, drawn.emissive_map});
	}
	if (entry != nullptr) {
		textures.insert(textures.end(), drawn.textures.begin(), drawn.textures.begin() + entry->textures.size());
		key[0] = drawn.surface_shader; // a group on the standard layout is shared by every shader without an entry
	}
	for (size_t i = 0; i < textures.size(); ++i) {
		const GpuTexture* texture = textures_.Find(textures[i]);
		key[i + 1] = texture != nullptr && texture->View(TexelReadOf(entry, i)) ? textures[i] : 0;
	}
	return key;
}

uint32_t WebGpuRenderer::DrawGroupOf(const uint32_t material) {
	drawGroups_.resize(drawMaterials_.size(), kNoGroup);
	uint32_t& group = drawGroups_[material];
	if (group == kNoGroup)
		group = firstOfGroup_.try_emplace(GroupKeyOf(drawMaterials_[material]), material).first->second;
	return group;
}

const wgpu::BindGroup& WebGpuRenderer::MaterialGroup(const uint32_t material) {
	const RenderMaterial& drawn = drawMaterials_[material];
	const MaterialGroupKey key = GroupKeyOf(drawn); // leaves the group's textures in groupTextures_
	const std::vector<flecs::entity_t>& textures = groupTextures_;
	auto [it, added] = materialGroups_.try_emplace(key);
	if (added) {
		const gfx::ManifestEntry* entry = pipelines_->EntryOf(drawn.surface_shader);
		const wgpu::Sampler& plain = samplers_.For({});
		std::vector<wgpu::BindGroupEntry> entries{BufferEntry(0, materialBuffer_, materialBuffer_.GetSize())};
		for (size_t i = 0; i < textures.size(); ++i) {
			const GpuTexture* texture = key[i + 1] != 0 ? textures_.Find(key[i + 1]) : nullptr;
			const uint32_t binding = gfx::MaterialTextureBinding(static_cast<uint32_t>(i));
			const wgpu::TextureView& absent = HasPbrMaps(entry) && i == kNormalIndex ? flatNormal_ : white_;
			entries.push_back(ViewEntry(binding, texture != nullptr ? texture->View(TexelReadOf(entry, i)) : absent));
			entries.push_back(SamplerEntry(binding + 1, texture != nullptr ? samplers_.For(texture->sampler) : plain));
		}
		it->second = MakeGroup(gpu_.device, pipelines_->MaterialLayoutOf(drawn.surface_shader), entries);
	}
	return it->second;
}

WebGpuRenderer::DrawData WebGpuRenderer::InstanceOf(const glm::mat4& model, const uint32_t material) {
	// A shape scaled flat (a size of 0) has no inverse; its normals then go through the model matrix as they are.
	const glm::mat3 linear(model);
	const bool invertible = std::abs(glm::determinant(linear)) > kSingularDeterminant;
	const glm::mat3 normal = invertible ? glm::inverseTranspose(linear) : linear;
	return {
		.model = model,
		.normal = {glm::vec4(normal[0], 0.0F), glm::vec4(normal[1], 0.0F), glm::vec4(normal[2], 0.0F)},
		.material = material,
		.spare = {},
	};
}

void WebGpuRenderer::CollectItem(const RenderFrame& frame, const uint32_t index, const bool shadow_caster) {
	const DrawItem& item = frame.draws[index];
	if (item.material >= frame.materials.size()) return;
	const uint32_t material = DrawMaterialOf(frame, item);
	const RenderMaterial& drawn = drawMaterials_[material];
	uint32_t group = kNoGroup;
	if (shadow_caster && drawn.fields.alpha_cutoff <= 0.0F) {
		// It reads no texture, so any group of its shader's layout does, and materials don't split the batch.
		const auto [it, added] = casterGroups_.try_emplace(drawn.surface_shader, kNoGroup);
		if (added) it->second = DrawGroupOf(material);
		group = it->second;
	}
	else {
		group = DrawGroupOf(material);
	}

	uint32_t& first = itemInstances_[index];
	const bool placed = first != kNoInstance;
	if (!placed) first = static_cast<uint32_t>(instances_.size());
	uint32_t instance = first;
	const auto add = [&](SurfaceDraw draw, const glm::mat4& model) {
		draw.key = shadow_caster ? DepthOnlyKeyOf(drawn, item, model, 1, kShadowBias)
								 : SurfaceKeyOf(drawn, item, model, samples_, frame.settings.depth_prepass);
		draw.group = group;
		draws_.push_back(draw);
		drawInstances_.push_back(instance++);
		if (!placed) instances_.push_back(InstanceOf(model, material));
	};
	const bool shape =
		ForEachUnitPart(item, [&](const UnitShape unit, const glm::mat4& model) { add({.shape = unit}, model); });
	if (shape || item.mesh == 0) return;
	const SkinRegion posed = PosedRegionOf(frame, item);
	if (posed.vertex_count > 0 && skinning_ == SkinningState::Pending) {
		++stats_.draws_skipped; // not posed until the skinning pass's shader is ready
		return;
	}
	add({.mesh = item.mesh, .part = item.part, .posed = posed}, item.transform);
}

void WebGpuRenderer::CollectDraws(const RenderFrame& frame, const View& view) {
	const auto start = std::chrono::steady_clock::now();
	const ViewEye eye = EyeOf(view);
	Frustum frustum;
	frustum.FromViewProj(view.proj * view.view);
	SplitDrawPasses(frame, frustum, eye.position, passes_);
	stats_.culled = passes_.culled;

	drawMaterials_.assign(frame.materials.begin(), frame.materials.end());
	mergedMaterials_.clear();
	firstOfGroup_.clear();
	drawGroups_.clear();
	casterGroups_.clear();
	drawInstances_.clear();
	instances_.clear();
	itemInstances_.assign(frame.draws.size(), kNoInstance);
	const auto collect = [&](const uint32_t index) {
		const size_t before = draws_.size();
		CollectItem(frame, index, false);
		BatchedCount(stats_, frame.draws[index].shape) += static_cast<int>(draws_.size() - before);
	};
	for (const uint32_t index : passes_.opaque) {
		collect(index);
	}
	// Grouped so each run of one pipeline, texture set and shape or mesh part is one instanced draw.
	drawOrder_.clear();
	batcher_.Append(draws_, 0, drawOrder_, runs_);
	opaqueRuns_ = runs_.size();
	const size_t opaque = draws_.size();
	// Translucent ones keep the back-to-front order: only neighbors that match share a draw.
	for (const uint32_t index : passes_.translucent) {
		collect(index);
	}
	for (size_t i = opaque; i < draws_.size(); ++i) {
		drawOrder_.push_back(static_cast<uint32_t>(i));
		if (i > opaque && draws_[i] == draws_[i - 1]) {
			++runs_.back().count;
		}
		else {
			runs_.push_back({.first = static_cast<uint32_t>(i), .count = 1});
		}
	}
	stats_.batched = static_cast<int>(draws_.size());

	shadowRuns_.assign(1, runs_.size());
	casterViews_.assign(shadowViews_.begin(), shadowViews_.begin() + cascades_);
	for (const uint32_t tile : staleTiles_) {
		casterViews_.push_back(localShadows_[tile].view);
	}
	CollectCasters(frame, casterViews_, casters_);
	tileWhole_.clear();
	for (size_t view = 0; view < casters_.size(); ++view) {
		const int skipped = stats_.draws_skipped;
		const auto first = static_cast<uint32_t>(draws_.size());
		for (const uint32_t index : casters_[view]) {
			CollectItem(frame, index, true);
		}
		if (view >= cascades_) tileWhole_.push_back(stats_.draws_skipped == skipped);
		batcher_.Append(draws_, first, drawOrder_, runs_);
		shadowRuns_.push_back(runs_.size());
	}
	stats_.group_ms = MillisecondsSince(start);
	if (draws_.empty()) return;

	drawData_.clear();
	for (const uint32_t index : drawOrder_) {
		drawData_.push_back(instances_[drawInstances_[index]]);
	}
	const uint64_t bytes = drawData_.size() * sizeof(DrawData);
	if (!drawBuffer_ || drawBuffer_.GetSize() < bytes) {
		drawBuffer_ =
			MakeBuffer(gpu_.device, GrownSize(bytes, kInitialDraws * sizeof(DrawData)), wgpu::BufferUsage::Storage);
		drawGroup_ = MakeGroup(gpu_.device, layouts_.draw, {BufferEntry(0, drawBuffer_, drawBuffer_.GetSize())});
	}
	gpu_.queue.WriteBuffer(drawBuffer_, 0, drawData_.data(), bytes);
}

void WebGpuRenderer::WriteLines(const RenderFrame& frame) {
	static_assert(sizeof(LineVertex) == 16, "LineVertex follows lines.wgsl's");
	lineVertices_ = 0;
	if (frame.lines.empty()) return;
	std::vector<LineVertex>& vertices = lineData_;
	vertices.clear();
	for (const Line3D& line : frame.lines) {
		vertices.push_back({.position = line.from, .color = line.color});
		vertices.push_back({.position = line.to, .color = line.color});
	}
	const uint64_t bytes = vertices.size() * sizeof(LineVertex);
	if (!lineBuffer_ || lineBuffer_.GetSize() < bytes) {
		lineBuffer_ = MakeBuffer(
			gpu_.device,
			GrownSize(bytes, kInitialLineVertices * sizeof(LineVertex)),
			wgpu::BufferUsage::Vertex
		);
	}
	gpu_.queue.WriteBuffer(lineBuffer_, 0, vertices.data(), bytes);
	lineVertices_ = static_cast<uint32_t>(vertices.size());
}

void WebGpuRenderer::DrawSurfaces(
	const wgpu::RenderPassEncoder& pass,
	const size_t first,
	const size_t last,
	const uint32_t slot,
	const wgpu::BindGroup& pass_group,
	const bool prepass
) {
	if (first == last) return;
	const auto start = std::chrono::steady_clock::now();
	const auto view_offset = static_cast<uint32_t>(slot * kViewStride);
	pass.SetBindGroup(0, frameGroup_, 1, &view_offset);
	pass.SetBindGroup(1, pass_group);
	pass.SetBindGroup(3, drawGroup_);

	const wgpu::RenderPipeline* bound_pipeline = nullptr;
	uint32_t bound_group = kNoGroup;
	const wgpu::Buffer* bound_indices = nullptr; // the bound geometry, known by its index buffer and posed region
	SkinRegion bound_posed{};
	for (size_t i = first; i < last; ++i) {
		const DrawRun& run = runs_[i];
		const SurfaceDraw& head = draws_[drawOrder_[run.first]];

		// The geometry: a unit shape, or a mesh part's run of its mesh's indices.
		const std::array<wgpu::Buffer, gfx::kVertexStreamCount>* streams = nullptr;
		const wgpu::Buffer* indices = nullptr;
		GpuMeshPart range;
		if (head.mesh == 0) {
			const ShapeBuffers& shape = shapes_[static_cast<size_t>(head.shape)];
			streams = &shape.streams;
			indices = &shape.indices;
			range.index_count = shape.index_count;
		}
		else if (const GpuMesh* mesh = meshes_.Find(head.mesh); mesh != nullptr && head.part < mesh->parts.size()) {
			streams = &mesh->streams;
			indices = &mesh->indices;
			range = mesh->parts[head.part];
		}
		if (indices == nullptr || !*indices || range.index_count == 0) {
			continue; // a mesh not uploaded yet, or one with no triangles: nothing to draw
		}

		if (const auto* build = pipelines_->Get(prepass ? PrepassKeyOf(head.key) : head.key)) {
			const wgpu::RenderPipeline* pipeline = &Use(*build);
			if (pipeline != bound_pipeline) {
				pass.SetPipeline(*pipeline);
				bound_pipeline = pipeline;
			}
			if (head.group != bound_group) {
				pass.SetBindGroup(2, MaterialGroup(head.group));
				bound_group = head.group;
			}
			const SkinRegion& posed = head.posed;
			if (indices != bound_indices || posed != bound_posed) {
				for (uint32_t slot = 0; slot < gfx::kVertexStreamCount; ++slot) {
					pass.SetVertexBuffer(slot, (*streams)[slot]);
				}
				if (posed.vertex_count > 0) {
					// The model's posed positions, then its posed normals, in place of the mesh's own.
					const uint64_t offset = uint64_t{posed.first_vertex} * kPosedVertexBytes;
					const uint64_t size = uint64_t{posed.vertex_count} * sizeof(glm::vec3);
					pass.SetVertexBuffer(0, posedBuffer_, offset, size);
					pass.SetVertexBuffer(1, posedBuffer_, offset + size, size);
				}
				pass.SetIndexBuffer(*indices, wgpu::IndexFormat::Uint32);
				bound_indices = indices;
				bound_posed = posed;
			}
			pass.DrawIndexed(range.index_count, run.count, range.first_index, 0, run.first);
			++stats_.draw_calls;
			stats_.instances += static_cast<int>(run.count);
		}
		else {
			++stats_.draws_skipped;
		}
	}
	stats_.draw_ms += MillisecondsSince(start);
}

const wgpu::RenderPipeline& WebGpuRenderer::Use(const gfx::PipelineBuild& build) {
	pipelinesSettled_ = pipelinesSettled_ && build.State() == gfx::BuildState::Ready;
	return build.Pipeline();
}

void WebGpuRenderer::DrawSky(
	const wgpu::RenderPassEncoder& pass,
	const View& view,
	const RenderEnvironment& environment
) {
	// A cube never filtered is black: the clear color shows until it is.
	const gfx::PipelineBuild* pipeline = environment_.Filled() ? sky_.Pipeline(samples_) : nullptr;
	if (pipeline != nullptr) {
		sky_.Draw(pass, Use(*pipeline), view, environment.intensity);
		++stats_.draw_calls;
	}
	else {
		++stats_.draws_skipped;
	}
}

void WebGpuRenderer::DrawLines(const wgpu::RenderPassEncoder& pass) {
	if (lineVertices_ == 0) return;
	const gfx::PipelineBuild* pipeline = LinesPipeline();
	if (pipeline == nullptr) {
		++stats_.draws_skipped;
		return;
	}
	const uint32_t no_offset = 0;
	pass.SetPipeline(Use(*pipeline));
	pass.SetBindGroup(0, frameGroup_, 1, &no_offset);
	pass.SetVertexBuffer(0, lineBuffer_, 0, uint64_t{lineVertices_} * sizeof(LineVertex));
	pass.Draw(lineVertices_);
	++stats_.draw_calls;
}

void WebGpuRenderer::Render(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::Render"};
	gpu_.instance.ProcessEvents(); // runs the device's callbacks: errors, loss, finished work, timestamp readbacks

	stats_ = {.gpu_timing = stats_.gpu_timing, .gpu_name = gpu_.adapter_name, .gpu_software = gpu_.software};
	for (const auto& time : timer_.TakeLatest()) {
		stats_.gpu_passes.push_back({.pass = time.pass, .ms = time.ms});
	}

	SyncAssets(frame);
	const wgpu::Texture target = surface_.Acquire();
	if (!target) {
		return;
	}
	const glm::uvec2 surface_size{target.GetWidth(), target.GetHeight()};
	viewport_ =
		window::FitCanvas(frame.settings.canvas, static_cast<int>(surface_size.x), static_cast<int>(surface_size.y));
	ResizeTargets(
		static_cast<uint32_t>(std::max(viewport_.width, 1)),
		static_cast<uint32_t>(std::max(viewport_.height, 1)),
		frame.settings.msaa_samples,
		frame.settings.depth_prepass
	);
	const RenderLight sun = MainDirectionalLight(frame.lights); // picked once: it shades and it casts
	WarmUp(frame);
	PrepareSkins(frame); // before CollectDraws, which binds the posed regions

	const View* view = frame.views.empty() ? nullptr : &frame.views.front();
	draws_.clear();
	runs_.clear();
	opaqueRuns_ = 0;
	shadowViews_.clear();
	localShadows_.clear();
	staleTiles_.clear();
	pipelinesSettled_ = true;
	cascades_ = 0;
	shadowRuns_.assign(1, 0);
	lineVertices_ = 0;
	if (view != nullptr) {
		profiling::Zone _lighting{"Renderer::Lighting"};
		const auto start = std::chrono::steady_clock::now();
		BuildLightClusters(frame.lights, MakeClusterView(*view), clusters_);
		stats_.light_cluster_ms = MillisecondsSince(start);
		ReportLightClusters(frame.lights, clusters_, stats_, warnedLights_);
		PrepareShadowMaps(frame, *view, sun);
		FindStaleTiles(frame);
		WriteLights();
		WriteViews(frame, *view, sun);
		CollectDraws(frame, *view); // merges each model part's material into drawMaterials_
		WriteMaterials(frame);
		WriteLines(frame);
	}
	canvas_.Prepare(frame.canvas, viewport_, surface_size);

	const float exposure = ExposureScale(frame.post_process.exposure);
	// A menu has nothing that could glow.
	const bool wants_bloom = view != nullptr && frame.post_process.bloom > 0.0F;
	const bool blooms = wants_bloom && bloom_.Prepare(colorView_, width_, height_, samples_);
	if (!wants_bloom) bloom_.Release();
	if (wants_bloom && !blooms) ++stats_.draws_skipped;
	const OutputUniforms output{
		.exposure = exposure,
		.desaturation = frame.post_process.tone_desaturation,
		.false_color = frame.settings.false_color ? 1U : 0U,
		.bloom = blooms ? frame.post_process.bloom : 0.0F,
	};
	gpu_.queue.WriteBuffer(outputBuffer_, 0, &output, sizeof(output));

	timer_.BeginFrame();
	const wgpu::CommandEncoder encoder = gpu_.device.CreateCommandEncoder();
	EncodeSkinning(frame, encoder); // once, before every view
	if (view != nullptr) {
		stats_.environment_filtered = environment_.Encode(frame.environment, encoder, timer_);
		if (!environment_.Holds(frame.environment)) ++stats_.draws_skipped;
	}
	EncodeShadowMaps(encoder);
	EncodeShadowAtlas(encoder);
	const bool prepassed = frame.settings.depth_prepass && opaqueRuns_ > 0;
	if (prepassed) EncodeDepthPrepass(encoder);
	{
		// Opaque, the sky, lines, then translucent, in one pass over the (multisampled) targets.
		const wgpu::RenderPassColorAttachment color{
			.view = colorView_,
			.resolveTarget = blooms ? bloom_.ResolveTarget() : nullptr,
			.loadOp = wgpu::LoadOp::Clear,
			.storeOp = wgpu::StoreOp::Store,
			.clearValue = ClearValue(frame.settings.clear_color, exposure),
		};
		const wgpu::RenderPassDepthStencilAttachment depth{
			.view = depthView_,
			.depthLoadOp = prepassed ? wgpu::LoadOp::Load : wgpu::LoadOp::Clear,
			.depthStoreOp = wgpu::StoreOp::Discard,
			.depthClearValue = gfx::kDepthClear,
		};
		const wgpu::RenderPassDescriptor descriptor{
			.colorAttachmentCount = 1,
			.colorAttachments = &color,
			.depthStencilAttachment = &depth,
			.timestampWrites = timer_.TimePass("scene"),
		};
		const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
		if (view != nullptr) {
			profiling::Zone _draw{"Renderer::Scene"};
			DrawSurfaces(pass, 0, opaqueRuns_, 0, passGroup_);
			// Before the lines, which blend with it.
			if (frame.environment.draw_background) DrawSky(pass, *view, frame.environment);
			DrawLines(pass);
			DrawSurfaces(pass, opaqueRuns_, shadowRuns_.front(), 0, passGroup_);
		}
		pass.End();
	}
	if (blooms) bloom_.Encode(encoder, timer_, exposure);
#ifdef ENGINE_DEBUG_UI
	if (WebGpuImGui::Shows(frame.debug_ui, debug::DebugImage::ShadowAtlas)) {
		atlasView_.Draw(encoder, localShadows_.empty() ? nullptr : shadowAtlas_);
	}
#endif
	{
		// The output step, the 2D list and the debug UI, onto the surface. Black bars where the Canvas doesn't reach.
		const wgpu::RenderPassColorAttachment color{
			.view = target.CreateView(),
			.loadOp = wgpu::LoadOp::Clear,
			.storeOp = wgpu::StoreOp::Store,
			.clearValue = {.r = 0.0, .g = 0.0, .b = 0.0, .a = 1.0},
		};
		const wgpu::RenderPassDescriptor descriptor{
			.colorAttachmentCount = 1,
			.colorAttachments = &color,
			.timestampWrites = timer_.TimePass("output"),
		};
		const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
		pass.SetViewport(
			static_cast<float>(viewport_.x),
			static_cast<float>(viewport_.y),
			static_cast<float>(width_),
			static_cast<float>(height_),
			0.0F,
			1.0F
		);
		OutputStep& step = CurrentOutput();
		if (PollOutput(step) == gfx::BuildState::Ready) {
			pass.SetPipeline(step.pipeline->Pipeline());
			pass.SetBindGroup(0, outputGroup_);
			pass.SetBindGroup(1, bloom_.Group());
			pass.Draw(kOutputVertices);
		}
		else {
			++stats_.draws_skipped; // nothing 3D shows this Frame
		}
		pass.SetViewport(
			0.0F,
			0.0F,
			static_cast<float>(surface_size.x),
			static_cast<float>(surface_size.y),
			0.0F,
			1.0F
		);
		if (!canvas_.Draw(pass, textures_, samplers_, white_)) {
			++stats_.draws_skipped; // nothing 2D shows this Frame
		}
		pass.SetScissorRect(0, 0, surface_size.x, surface_size.y);
#ifdef ENGINE_DEBUG_UI
		debug_ui_.Draw(frame.debug_ui, pass, atlasView_.Picture());
#endif
		pass.End();
	}
	timer_.Resolve(encoder);
	const wgpu::CommandBuffer commands = encoder.Finish();
	gpu_.queue.Submit(1, &commands);
	timer_.Submitted();
	// One refused pipeline voids the whole Frame's commands, the tiles' too.
	for (size_t i = 0; pipelinesSettled_ && i < staleTiles_.size(); ++i) {
		if (tileWhole_[i]) tileCache_.Drawn(localShadows_[staleTiles_[i]]);
	}
}

} // namespace engine::render
