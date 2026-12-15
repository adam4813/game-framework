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

// What tells one surface pipeline from another: the pipeline cache's key. The pass kind stands for the blend and depth
// state, the raster for cull and winding. The vertex layout (the one rigid layout) and the target formats (RGBA16F
// color, depth32float) have one value each in this phase, so they aren't in it.
struct SurfacePipelineKey {
	uint64_t shader{0}; // the surface shader: 0 for the standard one, the only one until custom shaders come
	ShaderVariant variant{};
	SurfaceRaster raster{};
	uint32_t samples{1}; // the targets' MSAA sample count

	auto operator<=>(const SurfacePipelineKey&) const = default;
};

} // namespace engine::gfx
