#include "shadow_tile_cache.hpp"

#include <algorithm>
#include <utility>

#include "shadow_views.hpp"

namespace engine::render {

namespace {

// Everywhere a caster came, went, or moved from or to.
std::vector<DrawBounds> TouchedBounds(const RenderFrame& frame, const DrawChanges& changes) {
	std::vector<DrawBounds> touched;
	touched.reserve(changes.added.size() + 2 * changes.moved.size() + changes.removed.size());
	for (const uint32_t draw : changes.added) {
		touched.push_back(frame.draws[draw].bounds);
	}
	for (const DrawChanges::Moved& moved : changes.moved) {
		touched.push_back(moved.old_bounds);
		touched.push_back(frame.draws[moved.draw].bounds);
	}
	for (const DrawChanges::Removed& removed : changes.removed) {
		touched.push_back(removed.old_bounds);
	}
	return touched;
}

// Bounds are tested this many at a time first, by a sphere around them: neighbors in a Frame mostly lie together, and a
// tile nothing touches is tested against all of them.
constexpr size_t kGroup = 16;

// The sphere around `bounds`.
DrawBounds Around(const std::span<const DrawBounds> bounds) {
	glm::vec3 low = bounds.front().center;
	glm::vec3 high = low;
	for (const DrawBounds& b : bounds) {
		low = glm::min(low, b.center - b.radius);
		high = glm::max(high, b.center + b.radius);
	}
	return {.center = (low + high) * 0.5F, .radius = glm::length(high - low) * 0.5F};
}

} // namespace

std::vector<uint32_t> ShadowTileCache::Stale(
	const std::span<const LocalShadow> shadows,
	const RenderFrame& frame,
	const DrawChanges& changes
) {
	std::vector<DrawBounds> touched;
	std::vector<DrawBounds> groups; // each kGroup of `touched`
	if (!changes.everything) {
		touched = TouchedBounds(frame, changes);
		for (size_t first = 0; first < touched.size(); first += kGroup) {
			groups.push_back(Around(std::span(touched).subspan(first, std::min(kGroup, touched.size() - first))));
		}
	}
	const auto touches = [&](const ShadowView& view) {
		const auto casts = [&](const DrawBounds& bounds) { return CastsInto(view, bounds); };
		for (size_t group = 0; group < groups.size(); ++group) {
			if (!casts(groups[group])) continue;
			const auto members = std::span(touched).subspan(group * kGroup);
			if (std::ranges::any_of(members.first(std::min(kGroup, members.size())), casts)) return true;
		}
		return false;
	};
	std::vector<uint32_t> stale;
	std::vector<LocalShadow> good;
	for (uint32_t i = 0; i < shadows.size(); ++i) {
		const LocalShadow& shadow = shadows[i];
		const auto same_map = [&](const LocalShadow& last) {
			return last.light == shadow.light
				   && last.tile == shadow.tile
				   && last.view.view_proj == shadow.view.view_proj;
		};
		const bool kept = !changes.everything && std::ranges::any_of(good_, same_map) && !touches(shadow.view);
		if (kept) {
			good.push_back(shadow);
		}
		else {
			stale.push_back(i);
		}
	}
	good_ = std::move(good);
	return stale;
}

void ShadowTileCache::Drawn(const LocalShadow& shadow) { good_.push_back(shadow); }

} // namespace engine::render
