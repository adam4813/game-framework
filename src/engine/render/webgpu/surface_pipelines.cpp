#include "surface_pipelines.hpp"

#include <algorithm>
#include <format>
#include <string>
#include <utility>

#include <spdlog/spdlog.h>

namespace engine::render {

namespace {

// How long a draw waits for its warmed pipeline to finish compiling before it builds its own.
constexpr uint64_t kWarmUpWaitNs = 5'000'000'000;

#ifdef ENGINE_DEBUG_UI
std::string Describe(const gfx::SurfacePipelineKey& key) {
	return std::format(
		"{} pass, {}{}{}{}{} samples",
		key.variant.pass == gfx::PassKind::Translucent ? "translucent" : "opaque",
		key.variant.alpha_mask ? "ALPHA_MASK, " : "",
		key.variant.unlit ? "UNLIT, " : "",
		key.raster.double_sided ? "double-sided, " : "",
		key.raster.mirrored ? "mirrored, " : "",
		key.samples
	);
}
#endif

} // namespace

SurfacePipelines::SurfacePipelines(
	const gfx::Gpu& gpu,
	const gfx::SurfaceLayouts& layouts,
	std::filesystem::path shader_dir
) : gpu_(gpu), layouts_(layouts), shaderDir_(std::move(shader_dir)) {
	gfx::ShaderSource fallback;
	fallback.AppendText(gfx::FallbackSurfaceWgsl(), "<fallback surface>");
	fallback_.build = std::make_unique<gfx::ShaderBuild>(gpu_, fallback, "fallback surface");

	const auto manifest = gfx::LoadShaderManifest(shaderDir_ / gfx::kManifestFile);
	if (!manifest) {
		spdlog::error("[render] {}; every surface draws magenta", manifest.error());
		return;
	}
	const auto standard = std::ranges::find(manifest->shaders, gfx::kStandardShaderFile, &gfx::ManifestEntry::path);
	if (standard == manifest->shaders.end()) {
		spdlog::error(
			"[render] {} lists no {}; every surface draws magenta",
			gfx::kManifestFile,
			gfx::kStandardShaderFile
		);
		return;
	}
	standard_ = *standard;
}

uint32_t SurfacePipelines::ModuleKey(const gfx::ShaderVariant& variant) {
	return (variant.alpha_mask ? 1U : 0U) | (variant.unlit ? 2U : 0U) | (variant.own_flags << 2U);
}

SurfacePipelines::Shader& SurfacePipelines::ShaderOf(const gfx::ShaderVariant& variant) {
	auto [it, added] = shaders_.try_emplace(ModuleKey(variant));
	Shader& shader = it->second;
	if (added && standard_) {
		auto source = gfx::ComposeSurfaceSource(shaderDir_, shaderDir_, *standard_, variant);
		if (source) {
			shader.build = std::make_unique<gfx::ShaderBuild>(gpu_, *source, standard_->path);
		}
		else {
			spdlog::error("[render] {}; its draws are magenta", source.error());
		}
	}
	return shader;
}

gfx::PipelineBuild& SurfacePipelines::Build(
	std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild>& pipelines,
	const Shader& shader,
	const gfx::SurfacePipelineKey& key,
	const gfx::PipelineMode mode,
	const char* label
) {
	auto [it, added] = pipelines.try_emplace(key);
	// A Sync build replaces an Async one still compiling; a build that failed stays failed, never retried each Frame.
	const bool replaces_pending = mode == gfx::PipelineMode::Sync
								  && it->second.Mode() == gfx::PipelineMode::Async
								  && it->second.State() == gfx::BuildState::Pending;
	if (added || replaces_pending) {
		it->second = gfx::BuildSurfacePipeline(gpu_, layouts_, shader.build->Module(), key, label, mode);
	}
	return it->second;
}

void SurfacePipelines::WarmUp(const std::span<const gfx::SurfacePipelineKey> keys) {
	for (const gfx::SurfacePipelineKey& key : keys) {
		if (pipelines_.contains(key)) continue;
		const Shader& shader = ShaderOf(key.variant);
		// A module still compiling is fine to build from; one that failed draws the fallback instead.
		if (shader.build == nullptr || shader.build->Poll(gpu_.instance) == gfx::BuildState::Failed) continue;
		Build(pipelines_, shader, key, gfx::PipelineMode::Async, gfx::kStandardShaderFile);
	}
}

const wgpu::RenderPipeline* SurfacePipelines::Fallback(const gfx::SurfacePipelineKey& key) {
	gfx::SurfacePipelineKey fallback = key;
	fallback.variant = {.pass = key.variant.pass};
	gfx::PipelineBuild& build = Build(fallbacks_, fallback_, fallback, gfx::PipelineMode::Sync, "fallback surface");
	build.Poll(gpu_.instance);
	return build.Usable() ? &build.Pipeline() : nullptr;
}

const wgpu::RenderPipeline* SurfacePipelines::Get(const gfx::SurfacePipelineKey& key) {
	const Shader& shader = ShaderOf(key.variant);
	if (shader.build == nullptr || shader.build->Poll(gpu_.instance) == gfx::BuildState::Failed) return Fallback(key);

	const auto found = pipelines_.find(key);
	if (found != pipelines_.end()) {
		// Warmed but still compiling: wait for it where the GPU can (desktop), rather than compile it a second time.
		found->second.Wait(gpu_, kWarmUpWaitNs);
		if (found->second.Usable()) return &found->second.Pipeline();
		if (found->second.State() == gfx::BuildState::Failed) return Fallback(key);
	}
#ifdef ENGINE_DEBUG_UI
	spdlog::warn(
		"[render] Pipeline '{} {}' {}; created synchronously this Frame",
		gfx::kStandardShaderFile,
		Describe(key),
		found == pipelines_.end() ? "was not in the warm-up" : "was still warming up"
	);
#endif
	gfx::PipelineBuild& build = Build(pipelines_, shader, key, gfx::PipelineMode::Sync, gfx::kStandardShaderFile);
	return build.Usable() ? &build.Pipeline() : Fallback(key);
}

} // namespace engine::render
