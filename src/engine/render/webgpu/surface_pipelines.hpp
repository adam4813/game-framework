#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <unordered_map>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"

namespace engine::render {

// The opaque pass's pipelines for the standard surface shader, one per variant (ALPHA_MASK, UNLIT) and raster state,
// made the first time a draw asks. A shader that fails to compile (its errors logged with file:line) or a missing file
// is drawn with the magenta fallback instead, and the game keeps running. Custom surface shaders come with their
// manifest textures and params.
class SurfacePipelines {
public:
	// `shader_dir` holds the engine's WGSL files and shaders.json.
	SurfacePipelines(const gfx::Gpu& gpu, const gfx::SurfaceLayouts& layouts, std::filesystem::path shader_dir);

	// The pipeline a draw of `variant` with `raster` uses: its own, the fallback when its shader failed, or null when
	// neither is ready (a browser answers a Frame or so later): skip the draw this Frame.
	[[nodiscard]] const wgpu::RenderPipeline* Get(const gfx::ShaderVariant& variant, gfx::SurfaceRaster raster);

private:
	static constexpr size_t kRasterCount = 4; // double-sided or not, times mirrored or not

	// A variant's compiled shader; no build when its source couldn't be composed.
	struct Shader {
		std::unique_ptr<gfx::ShaderBuild> build;
		std::array<std::optional<gfx::PipelineBuild>, kRasterCount> pipelines; // by RasterIndex
	};

	static size_t RasterIndex(gfx::SurfaceRaster raster);
	// The pipeline of `shader` for `raster`, built when first asked; null while it is Pending, or when it failed.
	const wgpu::RenderPipeline* PipelineOf(Shader& shader, gfx::SurfaceRaster raster, const char* label);
	const wgpu::RenderPipeline* Fallback(gfx::SurfaceRaster raster);
	Shader& ShaderOf(const gfx::ShaderVariant& variant);

	gfx::Gpu gpu_;
	const gfx::SurfaceLayouts& layouts_;
	std::filesystem::path shaderDir_;
	std::optional<gfx::ManifestEntry> standard_;   // the manifest's standard.wgsl; none when it can't be read
	std::unordered_map<uint32_t, Shader> shaders_; // by variant key
	Shader fallback_;
};

} // namespace engine::render
