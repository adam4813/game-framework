#pragma once

#include <compare>
#include <cstdint>

#include "shader_manifest.hpp"

// The key of a surface pipeline: what tells one from another in the Renderer's pipeline cache and its warm-up list.
// CPU only, so the warm-up's derivation is tested without a GPU.
namespace engine::gfx {

// How a surface pipeline rasterizes: cull back faces unless double-sided; a mirrored transform turns its faces
// clockwise, so its front faces wind clockwise.
struct SurfaceRaster {
	bool double_sided{false};
	bool mirrored{false};

	auto operator<=>(const SurfaceRaster&) const = default;
};

// WebGPU's depth bias, added to the depth a triangle writes: `constant` in steps of the smallest depth difference at
// its depth, `slope` times its steepest depth change per texel. Depth is reversed, so a negative bias pushes away from
// the viewer (or the light).
struct DepthBias {
	int32_t constant{0};
	float slope{0.0F};

	auto operator<=>(const DepthBias&) const = default;
};

// What tells one surface pipeline from another: the pipeline cache's key. The pass kind and `prepassed` stand for the
// blend and depth state, the raster for cull and winding. A depth-only pipeline says nothing of its use: a shadow map
// and a multisampled prepass differ in samples and bias. The vertex layout (the one rigid layout) and the target
// formats (RGBA16F color, depth32float) have one value each in this phase, so they aren't in it.
struct SurfacePipelineKey {
	uint64_t shader{0}; // the surface shader: 0 for the standard one, else its shader Asset's id
	ShaderVariant variant{};
	SurfaceRaster raster{};
	uint32_t samples{1}; // the targets' MSAA sample count
	DepthBias bias{};
	// An opaque one whose depth a prepass wrote: it shades only what is at that very depth, and writes none.
	bool prepassed{false};

	auto operator<=>(const SurfacePipelineKey&) const = default;
};

} // namespace engine::gfx
