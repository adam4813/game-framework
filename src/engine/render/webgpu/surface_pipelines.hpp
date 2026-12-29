#pragma once

#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/render_frame.hpp"

namespace engine::render {

// The pipeline cache for the surface shaders: the standard one (shader 0, standard.wgsl from the engine's shaders.json)
// and each other one, a shader Asset of the Frame's asset list (its id is SurfacePipelineKey::shader) compiled with
// its SurfaceInterface: its file beside its own shaders.json, its flags, and the material group generated from its
// textures and params. A pipeline per gfx::SurfacePipelineKey (shader, pass kind, flags, raster state, sample count),
// each variant's shader module compiled once and shared by the passes that shade alike. WarmUp starts the pipelines a
// Frame will need with CreateRenderPipelineAsync, ahead of their draws. Get never skips a draw: a warmed pipeline still
// compiling is waited for where the GPU can wait (desktop); one that isn't ready otherwise (never warmed, or still
// compiling in a browser) is made synchronously that Frame, with a warning in debug UI builds naming it. A shader that
// fails to compile (its errors logged with file:line), a missing file, or a shader Asset with no interface (its
// manifest doesn't list it) is drawn with the magenta fallback instead, and the game keeps running.
class SurfacePipelines {
public:
	// `engine_dir` holds the engine's WGSL files and shaders.json.
	SurfacePipelines(const gfx::Gpu& gpu, const gfx::SurfaceLayouts& layouts, std::filesystem::path engine_dir);

	// Keeps the shader Assets' surface shaders in step with the Frame's shader Assets: one new, or whose interface moved to another
	// version, is (re)made from scratch and compiles on first use; one gone is dropped. True when any changed, so
	// material groups made on an old layout are remade.
	bool Sync(std::span<const FrameAsset> assets);

	// The manifest entry `shader` is compiled from, or null: a shader Asset with no interface, or none synced. A null
	// entry's material group is the standard one.
	[[nodiscard]] const gfx::ManifestEntry* EntryOf(uint64_t shader) const;
	// The material group layout of `shader`'s pipelines: generated from its entry, or the standard one.
	[[nodiscard]] const wgpu::BindGroupLayout& MaterialLayoutOf(uint64_t shader) const;

	// Whether `shader` moves vertices with a vertex_offset of its own, so what it draws can change with nothing in the
	// Frame to show for it.
	[[nodiscard]] bool MovesVertices(uint64_t shader) const { return ShaderOf(shader).moves_vertices; }

	// Starts every pipeline in `keys` the cache doesn't hold yet, without waiting for any.
	void WarmUp(std::span<const gfx::SurfacePipelineKey> keys);

	// The pipeline a draw of `key` uses: its own, or the fallback when its shader failed. Null only when even the
	// fallback was refused. While it is Pending the draw may yet come to nothing.
	[[nodiscard]] const gfx::PipelineBuild* Get(const gfx::SurfacePipelineKey& key);

private:
	// A variant's compiled shader module; no build when its source couldn't be composed.
	struct Module {
		std::unique_ptr<gfx::ShaderBuild> build;
	};
	// One surface shader and everything made from it.
	struct Shader {
		std::optional<gfx::ManifestEntry> entry; // none: every draw is magenta
		std::filesystem::path dir;               // where its file and shaders.json are
		std::string label;                       // its file, as logs and pipeline labels name it
		uint32_t version{0};                     // its interface's, for a shader Asset
		bool moves_vertices{false};
		gfx::MaterialLayout layout;
		std::unordered_map<uint32_t, Module> modules; // by ModuleKey
		std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild> pipelines;
		std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild> fallbacks; // by key, its variant cleared
	};

	// The module key: the flags, not the pass kind, since every pass so far shades with the opaque pass file.
	static uint32_t ModuleKey(const gfx::ShaderVariant& variant);
	// The shader `id` names; the standard one for an id not synced (its draws then take the fallback, see Get).
	Shader& ShaderOf(uint64_t id);
	[[nodiscard]] const Shader& ShaderOf(uint64_t id) const;
	Module& ModuleOf(Shader& shader, const gfx::ShaderVariant& variant);
	// The pipeline of `key` from `module`, in `pipelines`: built with `mode` on `shader`'s layout when absent.
	gfx::PipelineBuild& Build(
		std::map<gfx::SurfacePipelineKey, gfx::PipelineBuild>& pipelines,
		const Shader& shader,
		const Module& module,
		const gfx::SurfacePipelineKey& key,
		gfx::PipelineMode mode,
		const std::string& label
	);
	const gfx::PipelineBuild* Fallback(Shader& shader, const gfx::SurfacePipelineKey& key);
	// Whether `id` names a shader this cache compiles: the standard one, or a synced shader Asset with an interface.
	[[nodiscard]] bool Compiles(uint64_t id) const;

	gfx::Gpu gpu_;
	const gfx::SurfaceLayouts& layouts_;
	std::filesystem::path engineDir_;
	Module fallback_;
	std::map<uint64_t, Shader> shaders_; // by shader Asset id; 0 is the standard shader
};

} // namespace engine::render
