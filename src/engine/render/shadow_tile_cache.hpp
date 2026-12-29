#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "draw_tracker.hpp"
#include "shadow_atlas.hpp"

namespace engine::render {

// Which tiles of the shadow atlas still hold the shadow map they need, so the rest of a Frame's work on them can be
// skipped. A tile is good only while every Frame since it was drawn kept it: a light out of view or over the budget for
// one Frame starts over, since nobody looked at what moved in its tiles meanwhile. No GPU calls.
class ShadowTileCache {
public:
	// The indices of the Frame's `shadows` that have to be drawn: those not drawn before at their place and from their
	// view, and those whose view holds something of `changes` (to `frame`), where it is or where it was. Forgets those
	// and every tile not in `shadows`.
	// Call Drawn for each one drawn; without it the tile is drawn again next Frame.
	[[nodiscard]] std::vector<uint32_t>
	Stale(std::span<const LocalShadow> shadows, const RenderFrame& frame, const DrawChanges& changes);

	// `shadow`'s tile now holds all of its map.
	void Drawn(const LocalShadow& shadow);

	// Every tile has to be drawn again.
	void Clear() { good_.clear(); }

private:
	std::vector<LocalShadow> good_;
};

} // namespace engine::render
