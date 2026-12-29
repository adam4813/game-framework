#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <webgpu/webgpu_cpp.h>

#include "engine/gfx/gfx.hpp"
#include "engine/render/draw_tracker.hpp"
#include "engine/render/render_stats.hpp"
#include "engine/render/shadow_atlas.hpp"
#include "engine/render/shadow_tile_cache.hpp"
#include "engine/render/shadow_views.hpp"
#include "shadow_clear.hpp"

namespace engine::render {

// One of the Frame's shadow maps.
struct ShadowMap {
	LocalShadow shadow; // a cascade has a view alone
	bool drawn{true};   // this Frame; false for a tile that still holds its map
	bool whole{true};   // none of its draws was left out: whoever leaves one out clears it
	// Its casters' draw calls in the Renderer's list, for the Renderer to fill in.
	size_t first_run{0};
	size_t last_run{0};
};

// The shadow maps and what draws into them: the main directional light's in the cascade array, a layer each, then the
// point and spot lights' in the tiles of the shadow atlas, kept until something in them changes (ADR 0014). No texture is
// made before a light needs it. A Frame: Prepare (or Clear, with no view), CollectCasters, Encode, then Submitted once
// the device took all of it.
class ShadowMaps {
public:
	ShadowMaps(const gfx::Gpu& gpu, const std::filesystem::path& shader_dir);

	// Works out the Frame's maps and which of them to draw, and writes what the shaders look them up by. True when a
	// resource Bind hands out was remade.
	bool Prepare(
		const RenderFrame& frame,
		const View& view,
		const RenderLight& sun,
		const DrawTracker::MovesVertices& moves_vertices,
		RenderStats& stats
	);
	void Clear();
	// Every tile is drawn again: something changed that DrawTracker doesn't compare.
	void InvalidateAll() { tracker_.InvalidateAll(); }

	// Puts the maps and their lookup buffer into the pass group's `entries`, which are in binding order. A texture not
	// made yet leaves its entry as it is.
	void Bind(std::span<wgpu::BindGroupEntry> entries) const;

	// The Frame's maps in the order the shaders number them: the cascades, then the tiles, a light's side by side.
	[[nodiscard]] std::span<const ShadowMap> Maps() const { return maps_; }
	[[nodiscard]] uint32_t Cascades() const { return cascades_; }
	// The first of `light`'s maps and how many there are.
	[[nodiscard]] glm::uvec2 MapsOf(LightKey light) const;
	// Null until a point or spot light casts, and in a Frame where none does.
	[[nodiscard]] wgpu::TextureView Atlas() const { return maps_.size() > cascades_ ? atlasView_ : nullptr; }

	// Calls `collect` for each map to draw with its casters, as indices into RenderFrame::draws.
	void CollectCasters(
		const RenderFrame& frame,
		const std::function<void(ShadowMap& map, std::span<const uint32_t> casters)>& collect
	);
	// Records a pass per cascade and one for the tiles to draw, if any. `draw` draws a map's casters into the pass's
	// viewport; `index` is the map's in Maps().
	void Encode(
		const wgpu::CommandEncoder& encoder,
		gfx::GpuTimer& timer,
		const std::function<void(const wgpu::RenderPassEncoder& pass, ShadowMap& map, uint32_t index)>& draw
	);
	// The tiles drawn whole are kept from here on. Without it they are drawn again next Frame.
	void Submitted();

private:
	// Each makes or grows what it names when it has to, and returns whether it did.
	bool MakeCascades(uint32_t size);
	bool MakeAtlas(uint32_t size);
	bool WriteLookups();

	gfx::Gpu gpu_;
	std::vector<ShadowMap> maps_;
	uint32_t cascades_{0}; // how many of them are the sun's

	wgpu::TextureView cascadeArray_;
	std::vector<wgpu::TextureView> layers_; // its layers, to draw into
	uint32_t cascadeSize_{0};
	wgpu::TextureView atlasView_;
	uint32_t atlasSize_{0};
	wgpu::Buffer lookups_; // a block for each of maps_, grown as needed

	ShadowAtlas atlas_; // which light has which tile, from Frame to Frame
	DrawTracker tracker_;
	ShadowTileCache tileCache_;
	ShadowClear clear_;
	std::vector<ShadowView> casterViews_;        // scratch: of the maps to draw
	std::vector<std::vector<uint32_t>> casters_; // scratch: each of casterViews_' draws
};

} // namespace engine::render
