#pragma once

#include <cstdint>
#include <string_view>

#include <webgpu/webgpu_cpp.h>

#include "gpu.hpp"
#include "shader_build.hpp"
#include "shaders/surface_pipeline_key.hpp"

// The fixed layout every surface shader's pipelines share (render phase 2, #149, section 3), within WebGPU's core
// limits (4 bind groups, 8 storage buffers a stage, 16 sampled textures a stage). assets/shaders/wgsl/bindings.wgsl
// and gfx::MaterialDeclarations declare the same bindings; change them together.
//
//   0  frame/view   one uniform buffer holding every view, picked by dynamic offset
//   1  pass         the 9 engine textures (1x1 dummies where their pass hasn't come), 2 samplers, and storage for the point
//                   lights, the cluster ranges, the cluster light indices and the shadow matrices
//   2  material     one layout per surface shader, generated from its shaders.json entry (MakeMaterialLayout): its
//                   storage buffer of material blocks (kMaterialBlockBytes apart), then a texture and sampler per PBR
//                   map (unless "pbr_maps" is off) and per texture of its own, up to 7
//   3  per draw     a storage buffer of Draw, indexed by instance_index; Draw::material picks its block of group 2
//
// Storage buffers: 6 of 8 in the fragment stage, 2 of 8 in the vertex stage.
namespace engine::gfx {

inline constexpr wgpu::TextureFormat kColorFormat = wgpu::TextureFormat::RGBA16Float;
// Reversed-Z: cleared to 0, nearer is greater (render::ReversedZProjection).
inline constexpr wgpu::TextureFormat kDepthFormat = wgpu::TextureFormat::Depth32Float;
inline constexpr float kDepthClear = 0.0F;

// The alignment of a dynamic offset into a uniform buffer: blocks picked by one lie a multiple of this many bytes apart.
inline constexpr uint64_t kUniformStride = 256;

namespace pass_binding {
inline constexpr uint32_t kTextureCount = 9; // bindings 0 to 8
inline constexpr uint32_t kShadowCascades = 0;
inline constexpr uint32_t kShadowAtlas = 1;
inline constexpr uint32_t kEnvironmentSpecular = 2;
inline constexpr uint32_t kEnvironmentBrdf = 4;
inline constexpr uint32_t kSampler = 9;
inline constexpr uint32_t kShadowSampler = 10;
inline constexpr uint32_t kPointLights = 11;
inline constexpr uint32_t kClusters = 12;
inline constexpr uint32_t kClusterLights = 13;
inline constexpr uint32_t kShadowMaps = 14;
} // namespace pass_binding

// The material group: binding 0 is the material blocks, then a texture and its sampler per texture, the PBR maps first
// (albedo, normal, orm, emissive), then the shader's own: texture i at binding 1 + 2i, its sampler at 2 + 2i.
[[nodiscard]] constexpr uint32_t MaterialTextureBinding(const uint32_t texture) { return 1 + texture * 2; }

// The 9 engine textures' kinds, in binding order: what their 1x1 dummies are made as.
enum class EngineTextureKind : uint8_t { DepthArray, Depth, Cube, Color2D, Color3D };
inline constexpr EngineTextureKind kEngineTextures[pass_binding::kTextureCount] = {
	EngineTextureKind::DepthArray, // shadow cascades
	EngineTextureKind::Depth,      // shadow atlas
	EngineTextureKind::Cube,       // environment: specular
	EngineTextureKind::Cube,       // environment: irradiance (spare: diffuse is SH9)
	EngineTextureKind::Color2D,    // environment: BRDF table
	EngineTextureKind::Color3D,    // probes: irradiance
	EngineTextureKind::Color3D,    // probes: distance
	EngineTextureKind::Color3D,    // probes: offsets
	EngineTextureKind::Color2D,    // ambient occlusion
};

// The groups every surface shader shares, and the standard shader's material group and pipeline layout (the PBR maps,
// no textures or params of its own).
struct SurfaceLayouts {
	wgpu::BindGroupLayout frame;
	wgpu::BindGroupLayout pass;
	wgpu::BindGroupLayout material;
	wgpu::BindGroupLayout draw;
	wgpu::PipelineLayout pipeline;
};

[[nodiscard]] SurfaceLayouts MakeSurfaceLayouts(const wgpu::Device& device);

// One surface shader's material group, generated from its manifest entry as MaterialDeclarations declares it, and the
// pipeline layout of the shared groups around it.
struct MaterialLayout {
	wgpu::BindGroupLayout group;
	wgpu::PipelineLayout pipeline;
};

[[nodiscard]] MaterialLayout
MakeMaterialLayout(const wgpu::Device& device, const SurfaceLayouts& layouts, const ManifestEntry& entry);

// The one rigid vertex layout: position (float32x3), normal (float32x3), uv0 (float32x2), color0 (unorm8x4) and
// tangent (snorm16x4, w the bitangent's sign, all 0 for none), each stream in its own vertex buffer, in that slot order.
// WebGPU's default limit is 8 buffers.
inline constexpr uint32_t kVertexStreamCount = 5;

// Makes the pipeline `key` names from a compiled surface variant (vs_main, fs_main and fs_depth_only) on `layout` (its
// shader's MaterialLayout::pipeline, or SurfaceLayouts::pipeline for the standard shader and the fallback), into
// kColorFormat and kDepthFormat targets of key.samples samples, culled and wound by key.raster, its depth moved by
// key.bias. Reversed-Z depth test (greater); the opaque pass writes depth with no blending, the translucent one blends
// over what's drawn (source alpha) without writing depth. A depth-only one has no color target, and a fragment stage
// only with ALPHA_MASK.
[[nodiscard]] PipelineBuild BuildSurfacePipeline(
	const Gpu& gpu,
	const wgpu::PipelineLayout& layout,
	const wgpu::ShaderModule& module,
	const SurfacePipelineKey& key,
	std::string_view label,
	PipelineMode mode
);

// The blend the translucent pass draws with, and lines and the 2D list: color and alpha both over what's there, weighted
// by the source alpha.
[[nodiscard]] wgpu::BlendState AlphaBlend();

// A surface shader's stand-in when it fails: every draw that uses it comes out magenta, placed as the shader would
// place it (no vertex_offset). Built from code, so it can't fail the way a file can; same layouts and vertex layout.
[[nodiscard]] std::string_view FallbackSurfaceWgsl();

} // namespace engine::gfx
