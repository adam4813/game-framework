#pragma once

#include <cstdint>
#include <string_view>

#include <webgpu/webgpu_cpp.h>

#include "gpu.hpp"
#include "shader_build.hpp"
#include "shaders/surface_pipeline_key.hpp"

// The fixed layout every surface shader's pipelines share (render phase 2, #149, section 3), within WebGPU's core
// limits (4 bind groups, 8 storage buffers a stage). assets/shaders/wgsl/bindings.wgsl and material.wgsl declare the
// same bindings; change both together.
//
//   0  frame/view   one uniform buffer holding every view, picked by dynamic offset (kUniformStride apart)
//   1  pass         the 9 engine textures (1x1 dummies until their passes come), 2 samplers, and storage for the point
//                   lights, the cluster ranges, the cluster light indices and the shadow matrices
//   2  material     the standard material: a uniform block (dynamic offset) and the 4 PBR maps with their samplers
//   3  per draw     a storage buffer of Draw, indexed by instance_index
//
// Storage buffers: 5 of 8 in the fragment stage, 1 of 8 in the vertex stage.
namespace engine::gfx {

inline constexpr wgpu::TextureFormat kColorFormat = wgpu::TextureFormat::RGBA16Float;
// Reversed-Z: cleared to 0, nearer is greater (render::ReversedZProjection).
inline constexpr wgpu::TextureFormat kDepthFormat = wgpu::TextureFormat::Depth32Float;
inline constexpr float kDepthClear = 0.0F;

// Bytes between views in group 0's buffer and between materials in group 2's: the dynamic offset alignment.
inline constexpr uint64_t kUniformStride = 256;

namespace pass_binding {
inline constexpr uint32_t kTextureCount = 9; // bindings 0 to 8
inline constexpr uint32_t kSampler = 9;
inline constexpr uint32_t kShadowSampler = 10;
inline constexpr uint32_t kPointLights = 11;
inline constexpr uint32_t kClusters = 12;
inline constexpr uint32_t kClusterLights = 13;
inline constexpr uint32_t kShadowMatrices = 14;
} // namespace pass_binding

// The standard material's group 2: binding 0 is its uniform block, then a texture and its sampler per map.
inline constexpr uint32_t kMaterialMapCount = 4; // albedo, normal, orm, emissive

// The 9 engine textures' kinds, in binding order: what their 1x1 dummies are made as.
enum class EngineTextureKind : uint8_t { DepthArray, Depth, Cube, Color2D, Color3D };
inline constexpr EngineTextureKind kEngineTextures[pass_binding::kTextureCount] = {
	EngineTextureKind::DepthArray, // shadow cascades
	EngineTextureKind::Depth,      // shadow atlas
	EngineTextureKind::Cube,       // environment: specular
	EngineTextureKind::Cube,       // environment: irradiance
	EngineTextureKind::Color2D,    // environment: BRDF table
	EngineTextureKind::Color3D,    // probes: irradiance
	EngineTextureKind::Color3D,    // probes: distance
	EngineTextureKind::Color3D,    // probes: offsets
	EngineTextureKind::Color2D,    // ambient occlusion
};

struct SurfaceLayouts {
	wgpu::BindGroupLayout frame;
	wgpu::BindGroupLayout pass;
	wgpu::BindGroupLayout material;
	wgpu::BindGroupLayout draw;
	wgpu::PipelineLayout pipeline;
};

[[nodiscard]] SurfaceLayouts MakeSurfaceLayouts(const wgpu::Device& device);

// The one rigid vertex layout: position (float32x3), normal (float32x3), uv0 (float32x2) and color0 (unorm8x4), each
// stream in its own vertex buffer, in that slot order.
inline constexpr uint32_t kVertexStreamCount = 4;

// Makes the pipeline `key` names from a compiled surface variant (vs_main and fs_main) on `layouts`, into kColorFormat
// and kDepthFormat targets of key.samples samples, culled and wound by key.raster. Reversed-Z depth test (greater);
// the opaque pass writes depth with no blending, the translucent one blends over what's drawn (source alpha) without
// writing depth.
[[nodiscard]] PipelineBuild BuildSurfacePipeline(
	const Gpu& gpu,
	const SurfaceLayouts& layouts,
	const wgpu::ShaderModule& module,
	const SurfacePipelineKey& key,
	std::string_view label,
	PipelineMode mode
);

// The blend the translucent pass draws with, raylib's alpha blending: color and alpha both over what's there, weighted
// by the source alpha.
[[nodiscard]] wgpu::BlendState AlphaBlend();

// A surface shader's stand-in when it fails: every draw that uses it comes out magenta, placed as the shader would
// place it (no vertex_offset). Built from code, so it can't fail the way a file can; same layouts and vertex layout.
[[nodiscard]] std::string_view FallbackSurfaceWgsl();

} // namespace engine::gfx
