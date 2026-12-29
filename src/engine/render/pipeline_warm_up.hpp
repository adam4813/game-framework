#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "engine/gfx/shaders/surface_pipeline_key.hpp"
#include "render_frame.hpp"

// Which surface pipelines a Frame needs, worked out on the CPU (no GPU), so the Renderer builds them ahead of the draws
// that use them (render phase 2, #149, "Pipeline cache and warm-up"). Nobody writes the list by hand.
namespace engine::render {

// The surface pipeline that draws `item`, or one unit part of it placed by `model` (mirroring is read from it), with
// `material` (its surface shader and own flags, its Material fields) into targets of `samples` samples. A translucent
// item draws in the translucent pass; an opaque one follows a depth prepass when `prepassed`.
[[nodiscard]] gfx::SurfacePipelineKey SurfaceKeyOf(
	const RenderMaterial& material,
	const DrawItem& item,
	const glm::mat4& model,
	uint32_t samples,
	bool prepassed
);

// The depth prepass's pipeline for what `opaque` draws. Every flag stays, UNLIT too, so both run the same shader module
// and can't disagree on a vertex's place or on what a cutout discards.
[[nodiscard]] gfx::SurfacePipelineKey PrepassKeyOf(const gfx::SurfacePipelineKey& opaque);

// The depth-only pipeline that draws `item` into depth targets of `samples` samples with `bias`: where SurfaceKeyOf's
// opaque one would write depth, a translucent item's too.
[[nodiscard]] gfx::SurfacePipelineKey DepthOnlyKeyOf(
	const RenderMaterial& material,
	const DrawItem& item,
	const glm::mat4& model,
	uint32_t samples,
	gfx::DepthBias bias
);

// Every surface pipeline the Frame's draws use: each material times the pass kinds, flags and raster states of its
// draws, the depth prepass's when the Frame's settings turn it on, and the shadow maps' depth-only ones of its casters
// when the main directional light casts, sorted, each once.
// Off-screen draws count (extraction never culls), so turning the camera needs none new. A draw whose material index is
// out of range needs none.
[[nodiscard]] std::vector<gfx::SurfacePipelineKey> DeriveWarmUp(const RenderFrame& frame, uint32_t samples);

// A version of the Frame's asset list: the same Assets at the same versions give the same value in any order, and an
// Asset added, removed or changed gives another. The Renderer derives its warm-up when this moves.
[[nodiscard]] uint64_t AssetListVersion(std::span<const FrameAsset> assets);

} // namespace engine::render
