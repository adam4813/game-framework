#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"

namespace engine::render {

// The pipeline cache for the standard surface shader: a pipeline per gfx::SurfacePipelineKey (pass kind, flags, raster
// state, sample count), each variant's shader module compiled once and shared by the passes that shade alike. WarmUp
// starts the pipelines a Frame will need with CreateRenderPipelineAsync, ahead of their draws. Get never skips a draw:
// a warmed pipeline still compiling is waited for where the GPU can wait (desktop); one that isn't ready otherwise
// (never warmed, or still compiling in a browser) is made synchronously that Frame, with a warning in debug UI builds
// naming it. A shader that fails to compile (its errors logged with file:line) or a missing
// file is drawn with the magenta fallback instead, and the game keeps running. Custom surface shaders come with their
// manifest textures and params.
class SurfacePipelines {
public:
	// `shader_dir` holds the engine's WGSL files and shaders.json.
	SurfacePipelines(const gfx::Gpu& gpu, const gfx::SurfaceLayouts& layouts, std::filesystem::path shader_dir);

	// Starts every pipeline in `keys` the cache doesn't hold yet, without waiting for any.
	void WarmUp(std::span<const gfx::SurfacePipelineKey> keys);

	// The pipeline a draw of `key` uses: its own, or the fallback when its shader failed. Null only when even the
	// fallback was refused.
	[[nodiscard]] const wgpu::RenderPipeline* Get(const gfx::SurfacePipelineKey& key);

	// How many pipelines Get had to make synchronously since the cache was made: a warm-up miss each.
	[[nodiscard]] int SyncBuilds() const { return syncBuilds_; }

private:
	// A variant's compiled shader; no build when its source couldn't be composed.
	struct Shader {
		std::unique_ptr<gfx::ShaderBuild> build;
	};

	// The module key: the flags, not the pass kind, since every pass so far shades with the opaque pass file.
	static uint32_t ModuleKey(const gfx::ShaderVariant& variant);
	Shader& ShaderOf(const gfx::ShaderVariant& variant);
	// The pipeline of `key` from `shader`'s module, in `pipelines`: built with `mode` when absent.
	gfx::PipelineBuild& Build(
		std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild>& pipelines,
		const Shader& shader,
		const gfx::SurfacePipelineKey& key,
		gfx::PipelineMode mode,
		const char* label
	);
	const wgpu::RenderPipeline* Fallback(const gfx::SurfacePipelineKey& key);

	gfx::Gpu gpu_;
	const gfx::SurfaceLayouts& layouts_;
	std::filesystem::path shaderDir_;
	std::optional<gfx::ManifestEntry> standard_;   // the manifest's standard.wgsl; none when it can't be read
	std::unordered_map<uint32_t, Shader> shaders_; // by ModuleKey
	std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild> pipelines_;
	Shader fallback_;
	std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild> fallbacks_; // by key, its variant cleared
	int syncBuilds_{0};
};

} // namespace engine::render
