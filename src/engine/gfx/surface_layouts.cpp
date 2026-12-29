#include "surface_layouts.hpp"

#include <array>
#include <vector>

namespace engine::gfx {

namespace {

constexpr auto kVertexAndFragment = wgpu::ShaderStage::Vertex | wgpu::ShaderStage::Fragment;
// What a shadow lookup reads, which a compute pass can do too.
constexpr auto kFragmentAndCompute = wgpu::ShaderStage::Fragment | wgpu::ShaderStage::Compute;

wgpu::BindGroupLayoutEntry Buffer(
	const uint32_t binding,
	const wgpu::ShaderStage visibility,
	const wgpu::BufferBindingType type,
	const bool dynamic
) {
	wgpu::BindGroupLayoutEntry entry;
	entry.binding = binding;
	entry.visibility = visibility;
	entry.buffer.type = type;
	entry.buffer.hasDynamicOffset = dynamic;
	return entry;
}

wgpu::BindGroupLayoutEntry
Texture(const uint32_t binding, const wgpu::TextureSampleType type, const wgpu::TextureViewDimension dimension) {
	wgpu::BindGroupLayoutEntry entry;
	entry.binding = binding;
	entry.visibility = wgpu::ShaderStage::Fragment;
	entry.texture.sampleType = type;
	entry.texture.viewDimension = dimension;
	return entry;
}

wgpu::BindGroupLayoutEntry Sampler(const uint32_t binding, const wgpu::SamplerBindingType type) {
	wgpu::BindGroupLayoutEntry entry;
	entry.binding = binding;
	entry.visibility = wgpu::ShaderStage::Fragment;
	entry.sampler.type = type;
	return entry;
}

wgpu::BindGroupLayoutEntry EngineTexture(const uint32_t binding, const EngineTextureKind kind) {
	switch (kind) {
	case EngineTextureKind::DepthArray:
		return Texture(binding, wgpu::TextureSampleType::Depth, wgpu::TextureViewDimension::e2DArray);
	case EngineTextureKind::Depth:
		return Texture(binding, wgpu::TextureSampleType::Depth, wgpu::TextureViewDimension::e2D);
	case EngineTextureKind::Cube:
		return Texture(binding, wgpu::TextureSampleType::Float, wgpu::TextureViewDimension::Cube);
	case EngineTextureKind::Color2D:
		return Texture(binding, wgpu::TextureSampleType::Float, wgpu::TextureViewDimension::e2D);
	case EngineTextureKind::Color3D:
		return Texture(binding, wgpu::TextureSampleType::Float, wgpu::TextureViewDimension::e3D);
	}
	return {};
}

wgpu::BindGroupLayout MakeLayout(const wgpu::Device& device, const std::vector<wgpu::BindGroupLayoutEntry>& entries) {
	const wgpu::BindGroupLayoutDescriptor descriptor{.entryCount = entries.size(), .entries = entries.data()};
	return device.CreateBindGroupLayout(&descriptor);
}

constexpr std::array<wgpu::VertexAttribute, kVertexStreamCount> kAttributes{{
	{.format = wgpu::VertexFormat::Float32x3, .offset = 0, .shaderLocation = 0},
	{.format = wgpu::VertexFormat::Float32x3, .offset = 0, .shaderLocation = 1},
	{.format = wgpu::VertexFormat::Float32x2, .offset = 0, .shaderLocation = 2},
	{.format = wgpu::VertexFormat::Unorm8x4, .offset = 0, .shaderLocation = 3},
	{.format = wgpu::VertexFormat::Snorm16x4, .offset = 0, .shaderLocation = 4},
}};
constexpr std::array<uint64_t, kVertexStreamCount> kStrides{12, 12, 8, 4, 8};

constexpr auto kFallbackWgsl =
	R"(// The fallback surface shader (gfx::FallbackSurfaceWgsl): magenta wherever a failed shader would draw.
struct Frame {
	view_proj: mat4x4f,
}
@group(0) @binding(0) var<uniform> frame: Frame;

struct Draw {
	model: mat4x4f,
	normal: mat3x3f,
	material: u32,
}
@group(3) @binding(0) var<storage, read> draws: array<Draw>;

@vertex
fn vs_main(@location(0) position: vec3f, @builtin(instance_index) instance: u32) -> @invariant @builtin(position) vec4f {
	return frame.view_proj * draws[instance].model * vec4f(position, 1.0);
}

@fragment
fn fs_main() -> @location(0) vec4f {
	return vec4f(1.0, 0.0, 1.0, 1.0);
}
)";

} // namespace

SurfaceLayouts MakeSurfaceLayouts(const wgpu::Device& device) {
	SurfaceLayouts layouts;
	layouts.frame = MakeLayout(
		device,
		{Buffer(0, kVertexAndFragment | wgpu::ShaderStage::Compute, wgpu::BufferBindingType::Uniform, true)}
	);

	std::vector<wgpu::BindGroupLayoutEntry> pass;
	for (uint32_t i = 0; i < pass_binding::kTextureCount; ++i) {
		pass.push_back(EngineTexture(i, kEngineTextures[i]));
	}
	pass.push_back(Sampler(pass_binding::kSampler, wgpu::SamplerBindingType::Filtering));
	pass.push_back(Sampler(pass_binding::kShadowSampler, wgpu::SamplerBindingType::Comparison));
	for (const uint32_t binding :
		 {pass_binding::kPointLights,
		  pass_binding::kClusters,
		  pass_binding::kClusterLights,
		  pass_binding::kShadowMaps}) {
		pass.push_back(Buffer(binding, wgpu::ShaderStage::Fragment, wgpu::BufferBindingType::ReadOnlyStorage, false));
	}
	for (auto& entry : pass) {
		if (entry.binding == pass_binding::kShadowCascades
			|| entry.binding == pass_binding::kShadowAtlas
			|| entry.binding == pass_binding::kShadowSampler
			|| entry.binding == pass_binding::kShadowMaps)
			entry.visibility = kFragmentAndCompute;
	}
	layouts.pass = MakeLayout(device, pass);

	layouts.draw = MakeLayout(device, {Buffer(0, kVertexAndFragment, wgpu::BufferBindingType::ReadOnlyStorage, false)});

	const MaterialLayout standard = MakeMaterialLayout(device, layouts, ManifestEntry{});
	layouts.material = standard.group;
	layouts.pipeline = standard.pipeline;
	return layouts;
}

MaterialLayout
MakeMaterialLayout(const wgpu::Device& device, const SurfaceLayouts& layouts, const ManifestEntry& entry) {
	std::vector<wgpu::BindGroupLayoutEntry> material{
		Buffer(0, kVertexAndFragment, wgpu::BufferBindingType::ReadOnlyStorage, false)
	};
	const auto textures = static_cast<uint32_t>(entry.MaterialTextureCount());
	for (uint32_t texture = 0; texture < textures; ++texture) {
		const uint32_t binding = MaterialTextureBinding(texture);
		material.push_back(Texture(binding, wgpu::TextureSampleType::Float, wgpu::TextureViewDimension::e2D));
		material.push_back(Sampler(binding + 1, wgpu::SamplerBindingType::Filtering));
	}
	MaterialLayout layout{.group = MakeLayout(device, material)};
	const std::array groups{layouts.frame, layouts.pass, layout.group, layouts.draw};
	const wgpu::PipelineLayoutDescriptor descriptor{
		.bindGroupLayoutCount = groups.size(),
		.bindGroupLayouts = groups.data(),
	};
	layout.pipeline = device.CreatePipelineLayout(&descriptor);
	return layout;
}

PipelineBuild BuildSurfacePipeline(
	const Gpu& gpu,
	const wgpu::PipelineLayout& layout,
	const wgpu::ShaderModule& module,
	const SurfacePipelineKey& key,
	const std::string_view label,
	const PipelineMode mode
) {
	std::array<wgpu::VertexBufferLayout, kVertexStreamCount> buffers;
	for (uint32_t i = 0; i < kVertexStreamCount; ++i) {
		buffers[i].arrayStride = kStrides[i];
		buffers[i].attributeCount = 1;
		buffers[i].attributes = &kAttributes[i];
	}
	const bool translucent = key.variant.pass == PassKind::Translucent;
	const bool depth_only = key.variant.pass == PassKind::DepthOnly;
	const wgpu::BlendState blend = AlphaBlend();
	const wgpu::ColorTargetState target{.format = kColorFormat, .blend = translucent ? &blend : nullptr};
	const wgpu::FragmentState fragment{
		.module = module,
		.entryPoint = depth_only ? "fs_depth_only" : "fs_main",
		.targetCount = depth_only ? 0U : 1U,
		.targets = depth_only ? nullptr : &target,
	};
	wgpu::DepthStencilState depth;
	depth.format = kDepthFormat;
	depth.depthWriteEnabled = translucent || key.prepassed ? wgpu::OptionalBool::False : wgpu::OptionalBool::True;
	depth.depthCompare = key.prepassed ? wgpu::CompareFunction::Equal : wgpu::CompareFunction::Greater;
	depth.depthBias = key.bias.constant;
	depth.depthBiasSlopeScale = key.bias.slope;
	const SurfaceRaster raster = key.raster;

	wgpu::RenderPipelineDescriptor descriptor;
	descriptor.label = wgpu::StringView{label.data(), label.size()};
	descriptor.layout = layout;
	descriptor.vertex.module = module;
	descriptor.vertex.entryPoint = "vs_main";
	descriptor.vertex.bufferCount = buffers.size();
	descriptor.vertex.buffers = buffers.data();
	descriptor.primitive.topology = wgpu::PrimitiveTopology::TriangleList;
	descriptor.primitive.frontFace = raster.mirrored ? wgpu::FrontFace::CW : wgpu::FrontFace::CCW;
	descriptor.primitive.cullMode = raster.double_sided ? wgpu::CullMode::None : wgpu::CullMode::Back;
	descriptor.depthStencil = &depth;
	descriptor.multisample.count = key.samples;
	// Depth alone needs a fragment stage only to discard.
	descriptor.fragment = depth_only && !key.variant.alpha_mask ? nullptr : &fragment;
	return {gpu, descriptor, label, mode};
}

wgpu::BlendState AlphaBlend() {
	const wgpu::BlendComponent over{
		.operation = wgpu::BlendOperation::Add,
		.srcFactor = wgpu::BlendFactor::SrcAlpha,
		.dstFactor = wgpu::BlendFactor::OneMinusSrcAlpha,
	};
	return {.color = over, .alpha = over};
}

std::string_view FallbackSurfaceWgsl() { return kFallbackWgsl; }

} // namespace engine::gfx
