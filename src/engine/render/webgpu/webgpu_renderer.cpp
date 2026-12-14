#include "webgpu_renderer.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <tuple>
#include <chrono>
#include <cstring>
#include <utility>

#include <glm/gtc/matrix_inverse.hpp>
#include <spdlog/spdlog.h>

#include "engine/gfx/shaders/shader_source.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/render/frustum.hpp"

namespace engine::render {

namespace {

constexpr double kChannelMax = 255.0; // an Rgba channel at full

wgpu::Color ToColor(const core::Rgba color) {
	return {
		.r = color.r / kChannelMax,
		.g = color.g / kChannelMax,
		.b = color.b / kChannelMax,
		.a = color.a / kChannelMax,
	};
}

// An Rgba as the shaders take it: rgb in 0..1, and `w` in a.
glm::vec4 ToShaderColor(const core::Rgba color, const float w) {
	return {static_cast<float>(color.r) / 255.0F, static_cast<float>(color.g) / 255.0F,
			static_cast<float>(color.b) / 255.0F, w};
}

// Group 0's uniforms, laid out as bindings.wgsl's Frame.
struct FrameUniforms {
	glm::mat4 view_proj{1.0F};
	glm::vec4 eye{0.0F};
	glm::vec4 forward{0.0F};
	glm::vec4 viewport{0.0F};
	glm::vec4 sun_direction{0.0F};
	glm::vec4 sun_color{0.0F};
	glm::vec4 sun_shading{0.0F};
	glm::vec4 ambient{0.0F};
	glm::uvec4 cluster_grid{0U};
	glm::vec4 cluster_slice{0.0F};
};
static_assert(sizeof(FrameUniforms) == 208, "FrameUniforms follows bindings.wgsl's Frame");
static_assert(sizeof(FrameUniforms) <= gfx::kUniformStride);

// Group 2's uniform block, laid out as material.wgsl's Material (32 bytes: WGSL rounds it to its 16-byte alignment).
struct MaterialUniforms {
	glm::vec4 color{1.0F};
	float alpha_cutoff{0.0F};
	float padding[3]{};
};
static_assert(sizeof(MaterialUniforms) == 32, "MaterialUniforms follows material.wgsl's Material");

// One point light, laid out as bindings.wgsl's PointLight.
struct PointLightData {
	glm::vec4 position_range;
	glm::vec4 color;
	glm::vec4 falloff;
	glm::vec4 spare;
};
static_assert(sizeof(PointLightData) == 64);

constexpr uint64_t kDrawSize = sizeof(glm::mat4) * 2; // bindings.wgsl's Draw: model and normal matrix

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

wgpu::TextureView DummyView(const wgpu::Texture& texture, const gfx::EngineTextureKind kind) {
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

int& BatchedCount(RenderStats& stats, const DrawShape shape) {
	switch (shape) {
	case DrawShape::Cube: return stats.batched_cubes;
	case DrawShape::Sphere: return stats.batched_spheres;
	case DrawShape::Quad: return stats.batched_quads;
	case DrawShape::Capsule: return stats.batched_capsules;
	case DrawShape::Mesh: break;
	}
	return stats.batched_meshes;
}

double MillisecondsSince(const std::chrono::steady_clock::time_point start) {
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

constexpr uint32_t kOutputVertices = 3; // the output step's one triangle

} // namespace

WebGpuRenderer::WebGpuRenderer(gfx::Gpu gpu, gfx::Surface& surface, const std::filesystem::path& asset_dir) :
		gpu_(std::move(gpu)), surface_(surface)
#ifdef ENGINE_DEBUG_UI
		,
		debug_ui_(gpu_.device, surface.Format())
#endif
		,
		timer_(gpu_), layouts_(gfx::MakeSurfaceLayouts(gpu_.device)), samplers_(gpu_.device) {
	if (timer_.Supported()) {
		stats_.gpu_timing = gfx::GpuTimer::Coarse() ? GpuTiming::Coarse : GpuTiming::Precise;
	}
	const std::filesystem::path shader_dir = asset_dir / "shaders" / "wgsl";
	pipelines_ = std::make_unique<SurfacePipelines>(gpu_, layouts_, shader_dir);

	constexpr auto kVertex = wgpu::BufferUsage::Vertex;
	for (int i = 0; i < kUnitShapeCount; ++i) {
		const ShapeMesh mesh = MakeUnitShape(static_cast<UnitShape>(i));
		ShapeBuffers& buffers = shapes_[static_cast<size_t>(i)];
		buffers.streams[0] = MakeVertexBuffer(gpu_, mesh.positions, kVertex);
		buffers.streams[1] = MakeVertexBuffer(gpu_, mesh.normals, kVertex);
		buffers.streams[2] = MakeVertexBuffer(gpu_, mesh.uvs, kVertex);
		buffers.streams[3] = MakeVertexBuffer(gpu_, std::vector<uint32_t>(mesh.positions.size(), 0xFFFFFFFFU), kVertex);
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

	constexpr auto kUniform = wgpu::BufferUsage::Uniform;
	constexpr auto kStorage = wgpu::BufferUsage::Storage;
	frameBuffer_ = MakeBuffer(gpu_.device, gfx::kUniformStride, kUniform);
	lightBuffer_ = MakeBuffer(gpu_.device, sizeof(PointLightData) * kMaxVisibleLights, kStorage);
	clusterBuffer_ = MakeBuffer(gpu_.device, sizeof(glm::uvec2) * kClusterCount, kStorage);
	indexBuffer_ = MakeBuffer(gpu_.device, sizeof(uint32_t) * kClusterCount * kMaxLightsPerCluster, kStorage);
	shadowBuffer_ = MakeBuffer(gpu_.device, sizeof(glm::mat4), kStorage);

	frameGroup_ = MakeGroup(gpu_.device, layouts_.frame, {BufferEntry(0, frameBuffer_, sizeof(FrameUniforms))});

	std::vector<wgpu::BindGroupEntry> pass;
	for (uint32_t i = 0; i < gfx::pass_binding::kTextureCount; ++i) {
		const gfx::EngineTextureKind kind = gfx::kEngineTextures[i];
		dummies_.push_back(MakeDummy(gpu_.device, kind));
		pass.push_back(ViewEntry(i, DummyView(dummies_.back(), kind)));
	}
	pass.push_back(
		SamplerEntry(gfx::pass_binding::kSampler, samplers_.For({.filter = assets::TextureFilter::Linear}))
	);
	wgpu::SamplerDescriptor shadow;
	shadow.compare = wgpu::CompareFunction::Greater; // reversed-Z
	pass.push_back(SamplerEntry(gfx::pass_binding::kShadowSampler, gpu_.device.CreateSampler(&shadow)));
	pass.push_back(BufferEntry(gfx::pass_binding::kPointLights, lightBuffer_, lightBuffer_.GetSize()));
	pass.push_back(BufferEntry(gfx::pass_binding::kClusters, clusterBuffer_, clusterBuffer_.GetSize()));
	pass.push_back(BufferEntry(gfx::pass_binding::kClusterLights, indexBuffer_, indexBuffer_.GetSize()));
	pass.push_back(BufferEntry(gfx::pass_binding::kShadowMatrices, shadowBuffer_, shadowBuffer_.GetSize()));
	passGroup_ = MakeGroup(gpu_.device, layouts_.pass, pass);

	BuildOutputPipeline(shader_dir);
}

WebGpuRenderer::~WebGpuRenderer() = default;

void WebGpuRenderer::BuildOutputPipeline(const std::filesystem::path& shader_dir) {
	wgpu::BindGroupLayoutEntry entry;
	entry.binding = 0;
	entry.visibility = wgpu::ShaderStage::Fragment;
	entry.texture.sampleType = wgpu::TextureSampleType::UnfilterableFloat;
	const wgpu::BindGroupLayoutDescriptor group{.entryCount = 1, .entries = &entry};
	outputLayout_ = gpu_.device.CreateBindGroupLayout(&group);
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &outputLayout_};
	outputPipelineLayout_ = gpu_.device.CreatePipelineLayout(&layout);

	gfx::ShaderSource source;
	if (auto loaded = source.AppendFile(shader_dir / "output.wgsl"); !loaded) {
		spdlog::error("[render] {}; nothing 3D shows", loaded.error());
		return;
	}
	outputShader_ = std::make_unique<gfx::ShaderBuild>(gpu_, source, "output.wgsl");
}

const wgpu::RenderPipeline* WebGpuRenderer::OutputPipeline() {
	if (outputShader_ == nullptr || outputShader_->Poll(gpu_.instance) != gfx::BuildState::Ready) return nullptr;
	if (!outputPipeline_) {
		const wgpu::ColorTargetState target{.format = surface_.Format()};
		const wgpu::FragmentState fragment{
			.module = outputShader_->Module(),
			.entryPoint = "fs_main",
			.targetCount = 1,
			.targets = &target,
		};
		wgpu::RenderPipelineDescriptor descriptor;
		descriptor.label = "output";
		descriptor.layout = outputPipelineLayout_;
		descriptor.vertex.module = outputShader_->Module();
		descriptor.vertex.entryPoint = "vs_main";
		descriptor.fragment = &fragment;
		outputPipeline_.emplace(gpu_, descriptor, "output");
	}
	return outputPipeline_->Poll(gpu_.instance) == gfx::BuildState::Ready ? &outputPipeline_->Pipeline() : nullptr;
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
			return UploadImage(gpu_, image_of(asset));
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
	// A material's group holds its textures' views, so one that moved or left is rebuilt when next drawn.
	if (changed) materialGroups_.clear();
}

void WebGpuRenderer::ResizeTargets(const uint32_t width, const uint32_t height) {
	if (width == width_ && height == height_ && color_) return;
	width_ = width;
	height_ = height;
	const wgpu::TextureDescriptor color{
		.usage = wgpu::TextureUsage::RenderAttachment | wgpu::TextureUsage::TextureBinding,
		.size = {.width = width, .height = height},
		.format = gfx::kColorFormat,
	};
	color_ = gpu_.device.CreateTexture(&color);
	colorView_ = color_.CreateView();
	const wgpu::TextureDescriptor depth{
		.usage = wgpu::TextureUsage::RenderAttachment,
		.size = {.width = width, .height = height},
		.format = gfx::kDepthFormat,
	};
	depthView_ = gpu_.device.CreateTexture(&depth).CreateView();
	outputGroup_ = MakeGroup(gpu_.device, outputLayout_, {ViewEntry(0, colorView_)});
}

void WebGpuRenderer::WriteFrameUniforms(
	const RenderFrame& frame,
	const View& view,
	const uint32_t width,
	const uint32_t height
) {
	const ViewEye eye = EyeOf(view);
	const RenderLight sun = MainDirectionalLight(frame.lights);
	const auto [slice_scale, slice_bias] = SliceMapping();
	const FrameUniforms uniforms{
		.view_proj = ReversedZProjection(view) * view.view,
		// Time stays 0 until the RenderFrame carries it, with the surface shaders that read it.
		.eye = glm::vec4(eye.position, 0.0F),
		.forward = glm::vec4(eye.forward, 0.0F),
		.viewport = {0.0F, 0.0F, static_cast<float>(width), static_cast<float>(height)},
		.sun_direction = glm::vec4(glm::normalize(sun.direction), 0.0F),
		.sun_color = ToShaderColor(sun.color, sun.intensity),
		.sun_shading = {sun.specular_strength, sun.shininess, 0.0F, 0.0F},
		.ambient = ToShaderColor(frame.environment.ambient_color, frame.environment.ambient_intensity),
		.cluster_grid = {kClusterTilesX, kClusterTilesY, kClusterSlices, static_cast<uint32_t>(clusters_.lights.size())},
		.cluster_slice = {slice_scale, slice_bias, 0.0F, 0.0F},
	};
	gpu_.queue.WriteBuffer(frameBuffer_, 0, &uniforms, sizeof(uniforms));
}

void WebGpuRenderer::WriteLights() {
	if (clusters_.lights.empty()) return; // the shaders skip the lookup
	std::vector<PointLightData> lights;
	lights.reserve(clusters_.lights.size());
	for (const RenderLight& light : clusters_.lights) {
		lights.push_back({
			.position_range = glm::vec4(light.position, light.range),
			.color = ToShaderColor(light.color, light.intensity),
			.falloff = glm::vec4(light.attenuation, 0.0F),
			.spare = glm::vec4(0.0F),
		});
	}
	gpu_.queue.WriteBuffer(lightBuffer_, 0, lights.data(), lights.size() * sizeof(PointLightData));
	static_assert(sizeof(ClusterRange) == sizeof(glm::uvec2), "ClusterRange is the shader's vec2u");
	gpu_.queue.WriteBuffer(
		clusterBuffer_,
		0,
		clusters_.clusters.data(),
		clusters_.clusters.size() * sizeof(ClusterRange)
	);
	if (clusters_.indices.empty()) return;
	indexData_.assign(clusters_.indices.begin(), clusters_.indices.end());
	gpu_.queue.WriteBuffer(indexBuffer_, 0, indexData_.data(), indexData_.size() * sizeof(uint32_t));
}

void WebGpuRenderer::WriteMaterials(const RenderFrame& frame) {
	const uint64_t needed = std::max<uint64_t>(frame.materials.size(), 1) * gfx::kUniformStride;
	if (!materialBuffer_ || materialBuffer_.GetSize() < needed) {
		materialBuffer_ = MakeBuffer(gpu_.device, GrownSize(needed, 16 * gfx::kUniformStride), wgpu::BufferUsage::Uniform);
		materialGroups_.clear();
	}
	uniformData_.assign(needed, 0);
	for (size_t i = 0; i < frame.materials.size(); ++i) {
		const Material& fields = frame.materials[i].fields;
		const MaterialUniforms uniforms{
			.color = ToShaderColor(fields.color, static_cast<float>(fields.color.a) / 255.0F),
			.alpha_cutoff = fields.alpha_cutoff,
		};
		std::memcpy(uniformData_.data() + i * gfx::kUniformStride, &uniforms, sizeof(uniforms));
	}
	gpu_.queue.WriteBuffer(materialBuffer_, 0, uniformData_.data(), uniformData_.size());
}

const wgpu::BindGroup& WebGpuRenderer::MaterialGroup(const RenderFrame& frame, const uint32_t material) {
	const GpuTexture* albedo = textures_.Find(frame.materials[material].albedo);
	const bool textured = albedo != nullptr && albedo->view;
	const flecs::entity_t key = textured ? frame.materials[material].albedo : 0;
	auto [it, added] = materialGroups_.try_emplace(key);
	if (added) {
		const wgpu::Sampler& plain = samplers_.For({});
		std::vector<wgpu::BindGroupEntry> entries{
			BufferEntry(0, materialBuffer_, sizeof(MaterialUniforms)),
			ViewEntry(1, textured ? albedo->view : white_),
			SamplerEntry(2, textured ? samplers_.For(albedo->sampler) : plain),
		};
		for (uint32_t map = 1; map < gfx::kMaterialMapCount; ++map) {
			entries.push_back(ViewEntry(1 + map * 2, white_));
			entries.push_back(SamplerEntry(2 + map * 2, plain));
		}
		it->second = MakeGroup(gpu_.device, layouts_.material, entries);
	}
	return it->second;
}

void WebGpuRenderer::CollectOpaqueDraws(const RenderFrame& frame, const View& view) {
	const auto start = std::chrono::steady_clock::now();
	Frustum frustum;
	frustum.FromViewProj(view.proj * view.view);
	SplitDrawPasses(frame, frustum, EyeOf(view).position, passes_);
	stats_.culled = passes_.culled;

	draws_.clear();
	for (const auto* list : {&passes_.direct, &passes_.batched}) {
		for (const uint32_t index : *list) {
			const DrawItem& item = frame.draws[index];
			if (item.material >= frame.materials.size()) continue;
			const Material& material = frame.materials[item.material].fields;
			const gfx::ShaderVariant variant{
				.alpha_mask = material.alpha_cutoff > 0.0F,
				.unlit = material.unlit || (item.flags & draw_flags::kUnlit) != 0U,
			};
			const bool double_sided = material.double_sided || (item.flags & draw_flags::kDoubleSided) != 0U;
			const size_t before = draws_.size();
			ForEachUnitPart(item, [&](const UnitShape shape, const glm::mat4& model) {
				const gfx::SurfaceRaster raster{
					.double_sided = double_sided,
					.mirrored = glm::determinant(glm::mat3(model)) < 0.0F,
				};
				draws_.push_back({
					.variant = variant,
					.raster = raster,
					.material = item.material,
					.shape = shape,
					.model = model,
				});
			});
			BatchedCount(stats_, item.shape) += static_cast<int>(draws_.size() - before);
		}
	}
	// Grouped so each run of one pipeline, material and shape is one instanced draw.
	const auto key = [](const OpaqueDraw& draw) {
		const uint32_t pipeline = (draw.variant.alpha_mask ? 1U : 0U) | (draw.variant.unlit ? 2U : 0U)
								  | (draw.raster.double_sided ? 4U : 0U) | (draw.raster.mirrored ? 8U : 0U);
		return std::tuple(pipeline, draw.material, draw.shape);
	};
	std::ranges::stable_sort(draws_, {}, key);
	stats_.batched = static_cast<int>(draws_.size());
	stats_.group_ms = MillisecondsSince(start);
	if (draws_.empty()) return;

	drawData_.clear();
	for (const OpaqueDraw& draw : draws_) {
		drawData_.push_back(draw.model);
		// A shape scaled flat (a size of 0) has no inverse; its normals then go through the model matrix as they are.
		const float det = glm::determinant(glm::mat3(draw.model));
		drawData_.push_back(std::abs(det) > 1e-12F ? glm::inverseTranspose(draw.model) : draw.model);
	}
	const uint64_t bytes = drawData_.size() * sizeof(glm::mat4);
	if (!drawBuffer_ || drawBuffer_.GetSize() < bytes) {
		drawBuffer_ = MakeBuffer(gpu_.device, GrownSize(bytes, 256 * kDrawSize), wgpu::BufferUsage::Storage);
		drawGroup_ = MakeGroup(gpu_.device, layouts_.draw, {BufferEntry(0, drawBuffer_, drawBuffer_.GetSize())});
	}
	gpu_.queue.WriteBuffer(drawBuffer_, 0, drawData_.data(), bytes);
}

void WebGpuRenderer::DrawOpaque(const wgpu::RenderPassEncoder& pass, const RenderFrame& frame) {
	const auto start = std::chrono::steady_clock::now();
	const uint32_t no_offset = 0;
	pass.SetBindGroup(0, frameGroup_, 1, &no_offset);
	pass.SetBindGroup(1, passGroup_);
	pass.SetBindGroup(3, drawGroup_);

	const wgpu::RenderPipeline* bound_pipeline = nullptr;
	uint32_t bound_material = UINT32_MAX;
	int bound_shape = -1;
	for (size_t first = 0; first < draws_.size();) {
		const OpaqueDraw& head = draws_[first];
		size_t end = first + 1;
		while (end < draws_.size() && draws_[end].variant == head.variant && draws_[end].raster == head.raster
			   && draws_[end].material == head.material && draws_[end].shape == head.shape) {
			++end;
		}
		const auto count = static_cast<uint32_t>(end - first);
		const wgpu::RenderPipeline* pipeline = pipelines_->Get(head.variant, head.raster);
		if (pipeline != nullptr) {
			if (pipeline != bound_pipeline) {
				pass.SetPipeline(*pipeline);
				bound_pipeline = pipeline;
			}
			if (head.material != bound_material) {
				const auto offset = static_cast<uint32_t>(head.material * gfx::kUniformStride);
				pass.SetBindGroup(2, MaterialGroup(frame, head.material), 1, &offset);
				bound_material = head.material;
			}
			const ShapeBuffers& shape = shapes_[static_cast<size_t>(head.shape)];
			if (static_cast<int>(head.shape) != bound_shape) {
				for (uint32_t slot = 0; slot < gfx::kVertexStreamCount; ++slot) {
					pass.SetVertexBuffer(slot, shape.streams[slot]);
				}
				pass.SetIndexBuffer(shape.indices, wgpu::IndexFormat::Uint32);
				bound_shape = static_cast<int>(head.shape);
			}
			pass.DrawIndexed(shape.index_count, count, 0, 0, static_cast<uint32_t>(first));
			++stats_.draw_calls;
			stats_.instances += static_cast<int>(count);
		}
		first = end;
	}
	stats_.draw_ms = MillisecondsSince(start);
}

void WebGpuRenderer::Render(const RenderFrame& frame) {
	profiling::Zone _zone{"Renderer::Render"};
	gpu_.instance.ProcessEvents(); // runs the device's callbacks: errors, loss, finished work, timestamp readbacks

	const GpuTiming timing = stats_.gpu_timing;
	stats_ = {};
	stats_.gpu_timing = timing;
	for (const auto& time : timer_.TakeLatest()) {
		stats_.gpu_passes.push_back({.pass = time.pass, .ms = time.ms});
	}

	SyncAssets(frame);
	const wgpu::Texture target = surface_.Acquire();
	if (!target) {
		return;
	}
	ResizeTargets(target.GetWidth(), target.GetHeight());

	const View* view = frame.views.empty() ? nullptr : &frame.views.front();
	if (view != nullptr) {
		profiling::Zone _lighting{"Renderer::Lighting"};
		const auto start = std::chrono::steady_clock::now();
		BuildLightClusters(frame.lights, MakeClusterView(*view), clusters_);
		stats_.light_cluster_ms = MillisecondsSince(start);
		ReportLightClusters(frame.lights, clusters_, stats_, warnedLights_);
		WriteLights();
		WriteFrameUniforms(frame, *view, width_, height_);
		WriteMaterials(frame);
		CollectOpaqueDraws(frame, *view);
	}

	timer_.BeginFrame();
	const wgpu::CommandEncoder encoder = gpu_.device.CreateCommandEncoder();
	{
		const wgpu::RenderPassColorAttachment color{
			.view = colorView_,
			.loadOp = wgpu::LoadOp::Clear,
			.storeOp = wgpu::StoreOp::Store,
			.clearValue = ToColor(frame.settings.clear_color),
		};
		const wgpu::RenderPassDepthStencilAttachment depth{
			.view = depthView_,
			.depthLoadOp = wgpu::LoadOp::Clear,
			.depthStoreOp = wgpu::StoreOp::Discard,
			.depthClearValue = gfx::kDepthClear,
		};
		const wgpu::RenderPassDescriptor descriptor{
			.colorAttachmentCount = 1,
			.colorAttachments = &color,
			.depthStencilAttachment = &depth,
			.timestampWrites = timer_.TimePass("opaque"),
		};
		const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
		if (view != nullptr && !draws_.empty()) {
			profiling::Zone _draw{"Renderer::Opaque"};
			DrawOpaque(pass, frame);
		}
		pass.End();
	}
	{
		const wgpu::RenderPassColorAttachment color{
			.view = target.CreateView(),
			.loadOp = wgpu::LoadOp::Clear,
			.storeOp = wgpu::StoreOp::Store,
			.clearValue = ToColor(frame.settings.clear_color),
		};
		const wgpu::RenderPassDescriptor descriptor{
			.colorAttachmentCount = 1,
			.colorAttachments = &color,
			.timestampWrites = timer_.TimePass("output"),
		};
		const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&descriptor);
		if (const wgpu::RenderPipeline* output = OutputPipeline()) {
			pass.SetPipeline(*output);
			pass.SetBindGroup(0, outputGroup_);
			pass.Draw(kOutputVertices);
		}
#ifdef ENGINE_DEBUG_UI
		debug_ui_.Draw(frame.debug_ui, pass);
#endif
		pass.End();
	}
	timer_.Resolve(encoder);
	const wgpu::CommandBuffer commands = encoder.Finish();
	gpu_.queue.Submit(1, &commands);
	timer_.Submitted();
}

} // namespace engine::render
