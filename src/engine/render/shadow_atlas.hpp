#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "render_frame.hpp"
#include "shadow_views.hpp"

// Which local lights cast shadows this Frame, and where each one's shadow map lies in the atlas they share: pure CPU
// work the Renderer draws from (ADR 0014).
namespace engine::render {

// The atlas's grid: its smallest tile is one cell of this many along each side.
inline constexpr uint32_t kAtlasCells = 16;

// Whether `light` is a local light that asks for a shadow and has light to cast one with.
[[nodiscard]] bool CastsLocalShadow(const RenderLight& light);

// Whether any of the Frame's lights may draw shadow maps, seen by the camera or not.
[[nodiscard]] bool AnyLightCasts(const RenderFrame& frame);

// The lights that get shadow maps, most important first, at most `budget`: the point and spot lights with
// casts_shadows whose range reaches what `camera` sees, in the order SortLightsByImportance keeps lights in.
[[nodiscard]] std::vector<RenderLight>
PickShadowedLights(std::span<const RenderLight> lights, const View& camera, uint32_t budget);

// How a light's tiles are shaped: `count` squares, each `cells` cells a side. A spot light has one, a point light one for
// each of its kCubeFaces views.
struct TileShape {
	uint32_t cells{1};
	uint32_t count{1};
	bool operator==(const TileShape&) const = default;
};

// The tiles each of `picked` (most important first) gets, by band: 4 cells a side, a quarter of the atlas, while no more
// than 6 tiles are given out, 2 cells up to 24, then 1. kMaxShadowedLights lights of 6 tiles always fit the atlas.
[[nodiscard]] std::vector<TileShape> TileShapes(std::span<const RenderLight> picked);

// A square of the atlas, in texels.
struct AtlasTile {
	uint32_t x{0};
	uint32_t y{0};
	uint32_t size{0};
	bool operator==(const AtlasTile&) const = default;
};

// Hands out the atlas's cells, as a quadtree would: a tile lies at a multiple of its own size. Keep one across Frames,
// so a light keeps its tiles until its shape changes, or the free cells are too scattered for another and every light is
// placed anew.
class ShadowAtlas {
public:
	// Gives picked[i] tiles of shapes[i], and takes back those of every other light. The shapes are TileShapes'.
	void Assign(std::span<const RenderLight> picked, std::span<const TileShape> shapes);

	// The tiles of `light` in an atlas of `atlas_size` texels a side; none when the last Assign didn't hold it.
	[[nodiscard]] std::vector<AtlasTile> TilesOf(flecs::entity_t light, uint32_t atlas_size) const;

private:
	struct Placed {
		flecs::entity_t light{0};
		TileShape shape;
		std::vector<glm::uvec2> tiles; // each one's first cell
	};

	// Takes cells for one more light; false when they don't fit.
	bool Place(flecs::entity_t light, TileShape shape);
	void Mark(const Placed& placed, bool taken);

	std::vector<Placed> placed_;
	std::array<bool, size_t{kAtlasCells} * kAtlasCells> taken_{};
};

// One tile to draw and look up.
struct LocalShadow {
	flecs::entity_t light{0};
	AtlasTile tile;
	ShadowView view;
};

// The Frame's local shadow maps as `camera` ranks its lights, at the size and budget the Frame's settings say. A light's
// tiles follow each other, a point light's in the order of its faces. `atlas` is the last Frame's, brought up to date.
[[nodiscard]] std::vector<LocalShadow> LocalShadows(const RenderFrame& frame, const View& camera, ShadowAtlas& atlas);

} // namespace engine::render
