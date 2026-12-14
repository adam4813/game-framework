#include "surface_pipelines.hpp"

#include <algorithm>
#include <utility>

#include <spdlog/spdlog.h>

#include "engine/gfx/shaders/surface_source.hpp"

namespace engine::render {

namespace {

constexpr auto kStandardShader = "standard.wgsl";

uint32_t VariantKey(const gfx::ShaderVariant& variant) {
	return (variant.alpha_mask ? 1U : 0U) | (variant.unlit ? 2U : 0U) | (variant.own_flags << 2U);
}

} // namespace

SurfacePipelines::SurfacePipelines(
	const gfx::Gpu& gpu,
	const gfx::SurfaceLayouts& layouts,
	std::filesystem::path shader_dir
) :
		gpu_(gpu), layouts_(layouts), shaderDir_(std::move(shader_dir)) {
	gfx::ShaderSource fallback;
	fallback.AppendText(gfx::FallbackSurfaceWgsl(), "<fallback surface>");
	fallback_.build = std::make_unique<gfx::ShaderBuild>(gpu_, fallback, "fallback surface");

	const auto manifest = gfx::LoadShaderManifest(shaderDir_ / gfx::kManifestFile);
	if (!manifest) {
		spdlog::error("[render] {}; every surface draws magenta", manifest.error());
		return;
	}
	const auto standard = std::ranges::find(manifest->shaders, kStandardShader, &gfx::ManifestEntry::path);
	if (standard == manifest->shaders.end()) {
		spdlog::error("[render] {} lists no {}; every surface draws magenta", gfx::kManifestFile, kStandardShader);
		return;
	}
	standard_ = *standard;
}

size_t SurfacePipelines::RasterIndex(const gfx::SurfaceRaster raster) {
	return (raster.double_sided ? 1U : 0U) | (raster.mirrored ? 2U : 0U);
}

SurfacePipelines::Shader& SurfacePipelines::ShaderOf(const gfx::ShaderVariant& variant) {
	auto [it, added] = shaders_.try_emplace(VariantKey(variant));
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

const wgpu::RenderPipeline*
SurfacePipelines::PipelineOf(Shader& shader, const gfx::SurfaceRaster raster, const char* label) {
	if (shader.build == nullptr || shader.build->Poll(gpu_.instance) != gfx::BuildState::Ready) return nullptr;
	auto& pipeline = shader.pipelines[RasterIndex(raster)];
	if (!pipeline) {
		pipeline = gfx::BuildSurfacePipeline(gpu_, layouts_, shader.build->Module(), raster, label);
	}
	return pipeline->Poll(gpu_.instance) == gfx::BuildState::Ready ? &pipeline->Pipeline() : nullptr;
}

const wgpu::RenderPipeline* SurfacePipelines::Fallback(const gfx::SurfaceRaster raster) {
	return PipelineOf(fallback_, raster, "fallback surface");
}

const wgpu::RenderPipeline* SurfacePipelines::Get(const gfx::ShaderVariant& variant, const gfx::SurfaceRaster raster) {
	Shader& shader = ShaderOf(variant);
	const gfx::BuildState compiled =
		shader.build != nullptr ? shader.build->Poll(gpu_.instance) : gfx::BuildState::Failed;
	if (compiled == gfx::BuildState::Pending) return nullptr;
	if (compiled == gfx::BuildState::Ready) {
		if (const auto* pipeline = PipelineOf(shader, raster, kStandardShader)) return pipeline;
		if (shader.pipelines[RasterIndex(raster)]->State() == gfx::BuildState::Pending) return nullptr;
	}
	return Fallback(raster);
}

} // namespace engine::render
