#include "light_clusters.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>

#include <glm/gtc/matrix_transform.hpp>
#include <spdlog/spdlog.h>

namespace engine::render {

namespace {

// Keeps a light at the camera from dividing by zero; any light this close is as important as it gets.
constexpr float kMinDistanceSquared = 1e-4f;

// How much `light` matters at `eye`: its intensity over its squared distance. Not finite for a NaN position.
float Importance(const RenderLight& light, const glm::vec3 eye) {
	const glm::vec3 offset = light.position - eye;
	return std::abs(light.intensity) / std::max(glm::dot(offset, offset), kMinDistanceSquared);
}

bool GivesLight(const RenderLight& light) {
	return light.kind != LightKind::Directional && light.intensity != 0.0f && light.range > 0.0f;
}

// An inclusive run of tiles or slices.
struct CellRange {
	int first;
	int last;
};

// The x, y and slice runs a light's sphere can reach.
struct LightBounds {
	CellRange x;
	CellRange y;
	CellRange slice;
};

// Depths bounding each slice. The ends are the clip depths, so everything drawn falls in a slice.
const std::array<float, kClusterSlices + 1>& SliceDepths() {
	static const auto depths = [] {
		std::array<float, kClusterSlices + 1> d{};
		for (int i = 0; i <= kClusterSlices; ++i) {
			const float t = static_cast<float>(i) / static_cast<float>(kClusterSlices);
			d[static_cast<std::size_t>(i)] = kFirstSliceDepth * std::pow(kLastSliceDepth / kFirstSliceDepth, t);
		}
		d.front() = kClipNear;
		d.back() = kClipFar;
		return d;
	}();
	return depths;
}

int SliceOf(const float depth) {
	if (depth <= kFirstSliceDepth) return 0;
	const auto [scale, bias] = SliceMapping();
	return std::min(static_cast<int>(std::log(depth) * scale + bias), kClusterSlices - 1);
}

// Where tile boundary `i` of `count` crosses the view, as a fraction of the half extent in [-1, 1].
float TileEdge(const int i, const int count) { return 2.0f * static_cast<float>(i) / static_cast<float>(count) - 1.0f; }

// The tiles along one screen axis a sphere can reach: `center` and `depth` are its view-space position on that axis and
// along the camera's look direction, `half_extent` the view's. Nothing when it is off the screen's edge.
std::optional<CellRange> TilesReached(
	const float center,
	const float depth,
	const float radius,
	const float half_extent,
	const bool orthographic,
	const int count
) {
	// Signed distance from the plane through tile boundary `i`, positive on its far side. A perspective camera's
	// boundaries all pass through the eye; an orthographic one's are parallel.
	const auto distance = [&](const int i) {
		const float edge = TileEdge(i, count) * half_extent;
		if (orthographic) return center - edge;
		return (center - edge * depth) / std::sqrt(1.0f + edge * edge);
	};
	CellRange range{.first = count, .last = -1};
	for (int tile = 0; tile < count; ++tile) {
		if (distance(tile) >= -radius && distance(tile + 1) <= radius) {
			range.first = std::min(range.first, tile);
			range.last = tile;
		}
	}
	if (range.last < 0) return std::nullopt;
	return range;
}

// Where a view-space sphere falls in the grid, or nothing when it misses the view.
std::optional<LightBounds> BoundsOf(const glm::vec3 center, const float radius, const ClusterView& view) {
	const float depth = -center.z;
	// Written so that a NaN position is rejected too.
	if (!(depth + radius >= kClipNear && depth - radius <= kClipFar)) return std::nullopt;
	const auto x = TilesReached(center.x, depth, radius, view.half_extent.x, view.orthographic, kClusterTilesX);
	if (!x) return std::nullopt;
	const auto y = TilesReached(center.y, depth, radius, view.half_extent.y, view.orthographic, kClusterTilesY);
	if (!y) return std::nullopt;
	return LightBounds{
		.x = *x,
		.y = *y,
		.slice = {.first = SliceOf(depth - radius), .last = SliceOf(std::min(depth + radius, kClipFar))},
	};
}

// Squared distance from `value` to the interval [lo, hi].
float SquaredGap(const float value, const float lo, const float hi) {
	const float gap = std::max({lo - value, value - hi, 0.0f});
	return gap * gap;
}

// Squared distance from a view-space coordinate to a tile's extent within a slice, as a box around the whole tile.
float SquaredTileGap(
	const float center,
	const int tile,
	const int count,
	const float half_extent,
	const bool orthographic,
	const float near_depth,
	const float far_depth
) {
	const float lo = TileEdge(tile, count) * half_extent;
	const float hi = TileEdge(tile + 1, count) * half_extent;
	if (orthographic) return SquaredGap(center, lo, hi);
	return SquaredGap(center, std::min(lo * near_depth, lo * far_depth), std::max(hi * near_depth, hi * far_depth));
}

// Adds light `index` to every cluster its sphere reaches and that has room.
void AssignLight(
	const uint16_t index,
	const glm::vec3 center,
	const float radius,
	const LightBounds& bounds,
	const ClusterView& view,
	LightClusters& out
) {
	const auto& depths = SliceDepths();
	const float radius_squared = radius * radius;
	for (int slice = bounds.slice.first; slice <= bounds.slice.last; ++slice) {
		const float near_depth = depths[static_cast<std::size_t>(slice)];
		const float far_depth = depths[static_cast<std::size_t>(slice) + 1];
		const float gap_z = SquaredGap(-center.z, near_depth, far_depth);
		for (int y = bounds.y.first; y <= bounds.y.last; ++y) {
			const float gap_yz = gap_z
								 + SquaredTileGap(
									 center.y,
									 y,
									 kClusterTilesY,
									 view.half_extent.y,
									 view.orthographic,
									 near_depth,
									 far_depth
								 );
			if (gap_yz > radius_squared) continue;
			for (int x = bounds.x.first; x <= bounds.x.last; ++x) {
				const float gap_x = SquaredTileGap(
					center.x,
					x,
					kClusterTilesX,
					view.half_extent.x,
					view.orthographic,
					near_depth,
					far_depth
				);
				if (gap_x + gap_yz > radius_squared) continue;

				const auto cluster = static_cast<std::size_t>(x + kClusterTilesX * (y + kClusterTilesY * slice));
				uint32_t& count = out.clusters[cluster].count;
				if (count >= static_cast<uint32_t>(kMaxLightsPerCluster)) {
					++out.cluster_dropped;
					continue;
				}
				out.slots[cluster * kMaxLightsPerCluster + count] = index;
				++count;
			}
		}
	}
}

} // namespace

ClusterView MakeClusterView(const View& view) {
	// Both projections put 1 / half the view's extent (at depth 1, or at every depth) on their diagonal.
	return {
		.view = view.view,
		.position = glm::vec3(glm::inverse(view.view)[3]),
		.orthographic = view.projection == Projection::Orthographic,
		.half_extent = {1.0f / view.proj[0][0], 1.0f / view.proj[1][1]},
	};
}

ClusterSliceMapping SliceMapping() {
	const float scale = static_cast<float>(kClusterSlices) / std::log(kLastSliceDepth / kFirstSliceDepth);
	return {.scale = scale, .bias = -std::log(kFirstSliceDepth) * scale};
}

void SortLightsByImportance(
	const std::span<const RenderLight> lights,
	const glm::vec3 eye,
	std::vector<uint32_t>& order
) {
	order.clear();
	for (std::size_t i = 0; i < lights.size(); ++i) {
		const RenderLight& light = lights[i];
		// A NaN position has no place to light, and it would break the sort.
		if (GivesLight(light) && std::isfinite(Importance(light, eye))) order.push_back(static_cast<uint32_t>(i));
	}
	// Sorts the indices in place, working the importance out again per comparison, so a Frame allocates nothing.
	std::ranges::sort(order, [&](const uint32_t a, const uint32_t b) {
		const float importance_a = Importance(lights[a], eye);
		const float importance_b = Importance(lights[b], eye);
		if (importance_a != importance_b) return importance_a > importance_b;
		return lights[a].Key() < lights[b].Key();
	});
}

void BuildLightClusters(const std::span<const RenderLight> lights, const ClusterView& view, LightClusters& out) {
	out.lights.clear();
	out.indices.clear();
	out.clusters.assign(kClusterCount, ClusterRange{});
	out.dropped = 0;
	out.cluster_dropped = 0;

	SortLightsByImportance(lights, view.position, out.order);
	// In importance order, so the budget keeps the most important lights in view and a full cluster has already taken
	// its most important ones.
	int visible = 0;
	bool slots_ready = false;
	for (const uint32_t index : out.order) {
		const RenderLight& light = lights[index];
		const auto center = glm::vec3(view.view * glm::vec4(light.position, 1.0f));
		const auto bounds = BoundsOf(center, light.range, view);
		if (!bounds) continue;
		if (++visible > kMaxVisibleLights) continue;
		if (!slots_ready) {
			out.slots.resize(static_cast<std::size_t>(kClusterCount) * kMaxLightsPerCluster);
			slots_ready = true;
		}
		const auto kept = static_cast<uint16_t>(out.lights.size());
		out.lights.push_back(light);
		AssignLight(kept, center, light.range, *bounds, view, out);
	}
	out.dropped = std::max(visible - kMaxVisibleLights, 0);
	if (out.lights.empty()) return;

	for (std::size_t cluster = 0; cluster < out.clusters.size(); ++cluster) {
		ClusterRange& range = out.clusters[cluster];
		range.first = static_cast<uint32_t>(out.indices.size());
		const auto begin = out.slots.begin() + static_cast<std::ptrdiff_t>(cluster * kMaxLightsPerCluster);
		out.indices.insert(out.indices.end(), begin, begin + range.count);
	}
}

void ReportLightClusters(
	const std::span<const RenderLight> lights,
	const LightClusters& clusters,
	RenderStats& stats,
	LightBudgetWarnings& warned
) {
	stats.lights =
		static_cast<int>(lights.size() - std::ranges::count(lights, LightKind::Directional, &RenderLight::kind));
	stats.lights_visible = static_cast<int>(clusters.lights.size());
	stats.lights_dropped = clusters.dropped;
	stats.lights_cluster_dropped = clusters.cluster_dropped;

	if (stats.lights <= kMaxVisibleLights) warned.visible = false;
	if (stats.lights <= kMaxLightsPerCluster) warned.cluster = false;
	if (clusters.dropped > 0 && !warned.visible) {
		warned.visible = true;
		spdlog::warn(
			"[render] {} point and spot lights in view; only the {} most important are used",
			stats.lights_visible + clusters.dropped,
			kMaxVisibleLights
		);
	}
	if (clusters.cluster_dropped > 0 && !warned.cluster) {
		warned.cluster = true;
		spdlog::warn(
			"[render] More than {} lights reach one part of the view; only the most important are used there",
			kMaxLightsPerCluster
		);
	}
}

} // namespace engine::render
