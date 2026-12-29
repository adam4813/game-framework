#include "shadow_atlas.hpp"

#include <algorithm>
#include <optional>

#include "frustum.hpp"
#include "light_clusters.hpp"
#include "render_passes.hpp"

namespace engine::render {

namespace {

// The most tiles given out while a light still gets ones of `cells` cells a side.
struct Band {
	uint32_t tiles;
	uint32_t cells;
};
constexpr std::array kBands{Band{.tiles = 6, .cells = 4}, Band{.tiles = 24, .cells = 2}};

} // namespace

bool CastsLocalShadow(const RenderLight& light) {
	if (!light.casts_shadows || light.range <= 0.0F) return false;
	return light.kind == LightKind::Point || (light.kind == LightKind::Spot && light.cone.outer > 0.0F);
}

bool AnyLightCasts(const RenderFrame& frame) {
	return MainDirectionalLight(frame.lights).casts_shadows
		   || (frame.settings.max_shadowed_lights > 0 && std::ranges::any_of(frame.lights, CastsLocalShadow));
}

std::vector<RenderLight>
PickShadowedLights(const std::span<const RenderLight> lights, const View& camera, const uint32_t budget) {
	std::vector<RenderLight> casting;
	if (budget == 0) return casting;
	Frustum frustum;
	frustum.FromViewProj(camera.proj * camera.view);
	for (const RenderLight& light : lights) {
		if (CastsLocalShadow(light) && frustum.ContainsSphere(light.position, light.range)) casting.push_back(light);
	}
	if (casting.empty()) return casting;
	std::vector<uint32_t> order;
	SortLightsByImportance(casting, EyeOf(camera).position, order);
	if (order.size() > budget) order.resize(budget);
	std::vector<RenderLight> picked;
	for (const uint32_t index : order) {
		picked.push_back(casting[index]);
	}
	return picked;
}

std::vector<TileShape> TileShapes(const std::span<const RenderLight> picked) {
	std::vector<TileShape> shapes;
	uint32_t tiles = 0;
	for (const RenderLight& light : picked) {
		TileShape shape{.count = light.kind == LightKind::Point ? kCubeFaces : 1};
		tiles += shape.count;
		const auto band = std::ranges::find_if(kBands, [&](const Band& b) { return tiles <= b.tiles; });
		if (band != kBands.end()) shape.cells = band->cells;
		shapes.push_back(shape);
	}
	return shapes;
}

void ShadowAtlas::Assign(const std::span<const RenderLight> picked, const std::span<const TileShape> shapes) {
	std::erase_if(placed_, [&](const Placed& placed) {
		const auto light = std::ranges::find(picked, placed.light, &RenderLight::Key);
		if (light != picked.end() && shapes[static_cast<size_t>(light - picked.begin())] == placed.shape) return false;
		Mark(placed, false);
		return true;
	});
	for (size_t i = 0; i < picked.size(); ++i) {
		if (std::ranges::contains(placed_, picked[i].Key(), &Placed::light) || Place(picked[i].Key(), shapes[i]))
			continue;
		// Enough cells are free but not side by side. Largest first, everything fits.
		placed_.clear();
		taken_.fill(false);
		for (size_t j = 0; j < picked.size(); ++j) {
			Place(picked[j].Key(), shapes[j]);
		}
		return;
	}
}

std::vector<AtlasTile> ShadowAtlas::TilesOf(const LightKey light, const uint32_t atlas_size) const {
	std::vector<AtlasTile> tiles;
	const auto placed = std::ranges::find(placed_, light, &Placed::light);
	if (placed == placed_.end()) return tiles;
	const uint32_t cell = atlas_size / kAtlasCells;
	for (const glm::uvec2 at : placed->tiles) {
		tiles.push_back({.x = at.x * cell, .y = at.y * cell, .size = placed->shape.cells * cell});
	}
	return tiles;
}

bool ShadowAtlas::Place(const LightKey light, const TileShape shape) {
	const auto free_square = [&]() -> std::optional<glm::uvec2> {
		for (uint32_t y = 0; y < kAtlasCells; y += shape.cells) {
			for (uint32_t x = 0; x < kAtlasCells; x += shape.cells) {
				bool free = true;
				for (uint32_t cell = 0; cell < shape.cells * shape.cells; ++cell) {
					free = free && !taken_[(y + cell / shape.cells) * kAtlasCells + x + cell % shape.cells];
				}
				if (free) return glm::uvec2{x, y};
			}
		}
		return std::nullopt;
	};
	Placed placed{.light = light, .shape = shape, .tiles = {}};
	for (uint32_t i = 0; i < shape.count; ++i) {
		const auto at = free_square();
		if (!at) {
			Mark(placed, false);
			return false;
		}
		placed.tiles.push_back(*at);
		Mark(placed, true);
	}
	placed_.push_back(std::move(placed));
	return true;
}

void ShadowAtlas::Mark(const Placed& placed, const bool taken) {
	const uint32_t side = placed.shape.cells;
	for (const glm::uvec2 at : placed.tiles) {
		for (uint32_t y = at.y; y < at.y + side; ++y) {
			for (uint32_t x = at.x; x < at.x + side; ++x) {
				taken_[size_t{y} * kAtlasCells + x] = taken;
			}
		}
	}
}

std::vector<LocalShadow> LocalShadows(const RenderFrame& frame, const View& camera, ShadowAtlas& atlas) {
	const std::vector<RenderLight> picked =
		PickShadowedLights(frame.lights, camera, frame.settings.max_shadowed_lights);
	atlas.Assign(picked, TileShapes(picked));
	std::vector<LocalShadow> shadows;
	for (const RenderLight& light : picked) {
		uint32_t face = 0;
		for (const AtlasTile& tile : atlas.TilesOf(light.Key(), frame.settings.shadow_atlas_size)) {
			const ShadowView view = light.kind == LightKind::Point ? PointShadowView(light, face++, tile.size)
																   : SpotShadowView(light, tile.size);
			shadows.push_back({.light = light.Key(), .tile = tile, .view = view});
		}
	}
	return shadows;
}

} // namespace engine::render
