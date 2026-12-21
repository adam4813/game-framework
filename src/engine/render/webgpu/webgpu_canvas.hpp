#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>

#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/asset_cache.hpp"
#include "engine/render/canvas_batch.hpp"
#include "webgpu_textures.hpp"

namespace engine::render {

// Draws the Frame's 2D list (RenderFrame::canvas) onto the window's surface through canvas.wgsl, one instanced quad
// pipeline (render phase 2, #149 section 8). Prepare turns the list into window-pixel instances and batches
// (canvas_batch.hpp) and uploads them; Draw records one draw per batch, each under its scissor rect with its texture.
// The pipeline targets the surface's format, one sample, blended as raylib blends 2D. Text draws from each font
// Asset's SDF atlas, which SyncFonts builds from the font's file when the Asset appears.
class WebGpuCanvas {
public:
	// A font Asset on the GPU: what places and shapes its glyphs (the atlas's pixels dropped once uploaded) and its
	// atlas, R8 and sampled linearly. No texture for a font whose file isn't a font: its text draws nothing.
	struct GpuFont {
		CanvasFont font;
		GpuTexture atlas;
	};

	WebGpuCanvas(const gfx::Gpu& gpu, wgpu::TextureFormat target_format, const std::filesystem::path& shader_dir);

	// Works out the Frame's instances and batches in `viewport` (the Canvas's letterbox in a `surface` sized window)
	// and writes them for Draw.
	void Prepare(std::span<const ui::UIDrawCommand> commands, const window::CanvasFit& viewport, glm::uvec2 surface);
	// Records the prepared batches into `pass`, whose target is the surface. Textures come from `textures` (a white
	// texel for one that isn't there, so its rect draws in its tint, as raylib draws it). Returns false when the list
	// had something to draw but the pipeline isn't usable yet (still compiling) or failed: nothing 2D shows. Leaves the
	// pass's scissor rect on the last batch's.
	bool Draw(
		const wgpu::RenderPassEncoder& pass,
		const AssetCache<GpuTexture>& textures,
		const TextureSamplers& samplers,
		const wgpu::TextureView& white
	);
	// Diffs the Frame's font Assets against the fonts on the GPU: a new font's atlas is built and uploaded, a gone one's
	// freed. A font file never changes while its Asset lives, nor the engine's own font.
	void SyncFonts(std::span<const FrameAsset> assets);
	// Drops the texture bind groups: a texture moved or left.
	void ForgetTextures() { textureGroups_.clear(); }

	// The batches Prepare made this Frame: one draw call each.
	[[nodiscard]] size_t BatchCount() const { return draws_.batches.size(); }
	// Whether its shader or pipeline is still compiling, so Draw would leave the list out. Starts the pipeline once its
	// shader compiled. False once it is ready, and when either failed.
	[[nodiscard]] bool Compiling();

private:
	[[nodiscard]] const wgpu::RenderPipeline* Pipeline();
	[[nodiscard]] const wgpu::BindGroup& TextureGroup(
		uint64_t texture,
		const AssetCache<GpuTexture>& textures,
		const TextureSamplers& samplers,
		const wgpu::TextureView& white
	);

	gfx::Gpu gpu_;
	wgpu::TextureFormat targetFormat_;
	std::unique_ptr<gfx::ShaderBuild> shader_;
	std::optional<gfx::PipelineBuild> pipeline_;
	wgpu::BindGroupLayout surfaceLayout_; // group 0: the surface's size
	wgpu::BindGroupLayout textureLayout_; // group 1: the batch's texture and sampler
	wgpu::PipelineLayout pipelineLayout_;
	wgpu::Buffer surfaceBuffer_;
	wgpu::BindGroup surfaceGroup_;
	wgpu::Buffer instanceBuffer_;                       // grown as needed
	std::map<uint64_t, wgpu::BindGroup> textureGroups_; // by image or font Asset (0: the white texel)
	AssetCache<GpuFont> fonts_;
	CanvasDraws draws_;
};

} // namespace engine::render
