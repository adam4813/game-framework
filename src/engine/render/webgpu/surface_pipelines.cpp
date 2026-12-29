#include "surface_pipelines.hpp"

#include <algorithm>
#include <format>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#include "engine/assets/assets.hpp"

namespace engine::render {

namespace {

// How long a draw waits for its warmed pipeline to finish compiling before it builds its own.
constexpr uint64_t kWarmUpWaitNs = 5'000'000'000;

#ifdef ENGINE_DEBUG_UI
const char* PassName(const gfx::PassKind pass) {
	switch (pass) {
	case gfx::PassKind::Opaque: return "opaque";
	case gfx::PassKind::Translucent: return "translucent";
	case gfx::PassKind::DepthOnly: return "depth-only";
	}
	return "unknown";
}

std::string Describe(const gfx::SurfacePipelineKey& key) {
	return std::format(
		"{} pass, {}{}{}{}{}{}{} samples",
		PassName(key.variant.pass),
		key.prepassed ? "after a depth prepass, " : "",
		key.variant.alpha_mask ? "ALPHA_MASK, " : "",
		key.variant.unlit ? "UNLIT, " : "",
		key.variant.own_flags != 0U ? std::format("own flags {:#x}, ", key.variant.own_flags) : std::string{},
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
	std::filesystem::path engine_dir
) : gpu_(gpu), layouts_(layouts), engineDir_(std::move(engine_dir)) {
	gfx::ShaderSource fallback;
	fallback.AppendText(gfx::FallbackSurfaceWgsl(), "<fallback surface>");
	fallback_.build = std::make_unique<gfx::ShaderBuild>(gpu_, fallback, "fallback surface");

	Shader& standard = shaders_[0];
	standard.dir = engineDir_;
	standard.label = gfx::kStandardShaderFile;
	standard.layout = {.group = layouts_.material, .pipeline = layouts_.pipeline};
	const auto manifest = gfx::LoadShaderManifest(engineDir_ / gfx::kManifestFile);
	if (!manifest) {
		spdlog::error("[render] {}; every surface draws magenta", manifest.error());
		return;
	}
	const auto entry = std::ranges::find(manifest->shaders, gfx::kStandardShaderFile, &gfx::ManifestEntry::path);
	if (entry == manifest->shaders.end()) {
		spdlog::error(
			"[render] {} lists no {}; every surface draws magenta",
			gfx::kManifestFile,
			gfx::kStandardShaderFile
		);
		return;
	}
	standard.entry = *entry;
}

bool SurfacePipelines::Sync(const std::span<const FrameAsset> assets) {
	bool changed = false;
	std::vector<uint64_t> live{0};
	// The entry is compared too: an interface removed and read again starts its version over.
	for (const FrameAsset& asset : assets) {
		if (asset.kind != assets::AssetType::Shader || asset.path == nullptr) continue;
		live.push_back(asset.id);
		const auto* surface = static_cast<const assets::SurfaceInterface*>(asset.data);
		const auto found = shaders_.find(asset.id);
		const bool same = found != shaders_.end()
						  && found->second.entry.has_value() == (surface != nullptr)
						  && (surface == nullptr
							  || (found->second.version == surface->version && *found->second.entry == surface->entry));
		if (same) continue;

		changed = true;
		const std::filesystem::path file{*asset.path};
		Shader shader{
			.dir = file.parent_path(),
			.label = file.filename().generic_string(),
			.moves_vertices = gfx::DeclaresVertexOffset(file),
			.layout = {.group = layouts_.material, .pipeline = layouts_.pipeline},
		};
		if (surface != nullptr) {
			shader.entry = surface->entry;
			shader.version = surface->version;
			shader.layout = gfx::MakeMaterialLayout(gpu_.device, layouts_, surface->entry);
		}
		shaders_.insert_or_assign(asset.id, std::move(shader));
	}
	changed |=
		std::erase_if(shaders_, [&](const auto& shader) { return std::ranges::find(live, shader.first) == live.end(); })
		> 0;
	return changed;
}

bool SurfacePipelines::Compiles(const uint64_t id) const {
	const auto found = shaders_.find(id);
	return found != shaders_.end() && found->second.entry.has_value();
}

const gfx::ManifestEntry* SurfacePipelines::EntryOf(const uint64_t shader) const {
	const Shader& found = ShaderOf(shader);
	return found.entry ? &*found.entry : nullptr;
}

const wgpu::BindGroupLayout& SurfacePipelines::MaterialLayoutOf(const uint64_t shader) const {
	return ShaderOf(shader).layout.group;
}

SurfacePipelines::Shader& SurfacePipelines::ShaderOf(const uint64_t id) {
	const auto found = shaders_.find(id);
	return found != shaders_.end() ? found->second : shaders_.at(0);
}

const SurfacePipelines::Shader& SurfacePipelines::ShaderOf(const uint64_t id) const {
	const auto found = shaders_.find(id);
	return found != shaders_.end() ? found->second : shaders_.at(0);
}

uint32_t SurfacePipelines::ModuleKey(const gfx::ShaderVariant& variant) {
	return (variant.alpha_mask ? 1U : 0U) | (variant.unlit ? 2U : 0U) | (variant.own_flags << 2U);
}

SurfacePipelines::Module& SurfacePipelines::ModuleOf(Shader& shader, const gfx::ShaderVariant& variant) {
	auto [it, added] = shader.modules.try_emplace(ModuleKey(variant));
	Module& module = it->second;
	if (added && shader.entry) {
		auto source = gfx::ComposeSurfaceSource(engineDir_, shader.dir, *shader.entry, variant);
		if (source) {
			module.build = std::make_unique<gfx::ShaderBuild>(gpu_, *source, shader.label);
		}
		else {
			spdlog::error("[render] {}; its draws are magenta", source.error());
		}
	}
	return module;
}

gfx::PipelineBuild& SurfacePipelines::Build(
	std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild>& pipelines,
	const Shader& shader,
	const Module& module,
	const gfx::SurfacePipelineKey& key,
	const gfx::PipelineMode mode,
	const std::string& label
) {
	auto [it, added] = pipelines.try_emplace(key);
	// A Sync build replaces an Async one still compiling; a build that failed stays failed, never retried each Frame.
	const bool replaces_pending = mode == gfx::PipelineMode::Sync
								  && it->second.Mode() == gfx::PipelineMode::Async
								  && it->second.State() == gfx::BuildState::Pending;
	if (added || replaces_pending) {
		it->second = gfx::BuildSurfacePipeline(gpu_, shader.layout.pipeline, module.build->Module(), key, label, mode);
	}
	return it->second;
}

void SurfacePipelines::WarmUp(const std::span<const gfx::SurfacePipelineKey> keys) {
	for (const gfx::SurfacePipelineKey& key : keys) {
		if (!Compiles(key.shader)) continue; // the fallback, made when first drawn
		Shader& shader = ShaderOf(key.shader);
		if (shader.pipelines.contains(key)) continue;
		const Module& module = ModuleOf(shader, key.variant);
		// A module still compiling is fine to build from; one that failed draws the fallback instead.
		if (module.build == nullptr || module.build->Poll(gpu_.instance) == gfx::BuildState::Failed) continue;
		Build(shader.pipelines, shader, module, key, gfx::PipelineMode::Async, shader.label);
	}
}

const gfx::PipelineBuild* SurfacePipelines::Fallback(Shader& shader, const gfx::SurfacePipelineKey& key) {
	gfx::SurfacePipelineKey fallback = key;
	fallback.variant = {.pass = key.variant.pass};
	gfx::PipelineBuild& build =
		Build(shader.fallbacks, shader, fallback_, fallback, gfx::PipelineMode::Sync, "fallback surface");
	build.Poll(gpu_.instance);
	return build.Usable() ? &build : nullptr;
}

const gfx::PipelineBuild* SurfacePipelines::Get(const gfx::SurfacePipelineKey& key) {
	Shader& shader = ShaderOf(key.shader);
	if (!Compiles(key.shader)) return Fallback(shader, key);
	const Module& module = ModuleOf(shader, key.variant);
	if (module.build == nullptr || module.build->Poll(gpu_.instance) == gfx::BuildState::Failed) {
		return Fallback(shader, key);
	}

	const auto found = shader.pipelines.find(key);
	if (found != shader.pipelines.end()) {
		// Warmed but still compiling: wait for it where the GPU can (desktop), rather than compile it a second time.
		found->second.Wait(gpu_, kWarmUpWaitNs);
		if (found->second.Usable()) return &found->second;
		if (found->second.State() == gfx::BuildState::Failed) return Fallback(shader, key);
	}
#ifdef ENGINE_DEBUG_UI
	spdlog::warn(
		"[render] Pipeline '{} {}' {}; created synchronously this Frame",
		shader.label,
		Describe(key),
		found == shader.pipelines.end() ? "was not in the warm-up" : "was still warming up"
	);
#endif
	gfx::PipelineBuild& build = Build(shader.pipelines, shader, module, key, gfx::PipelineMode::Sync, shader.label);
	return build.Usable() ? &build : Fallback(shader, key);
}

} // namespace engine::render
