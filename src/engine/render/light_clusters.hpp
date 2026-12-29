#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "render_frame.hpp"
#include "render_stats.hpp"

// Clustered forward shading's CPU half (ADR 0009), on the Renderer side: ranks the Frame's point and spot lights, culls
// them to the view, keeps the most important ones within the Frame's budget, and lists the lights that reach each cluster of
// the view frustum. The Renderer only uploads the result. No GPU calls, so it is unit tested directly.
namespace engine::render {

// The cluster grid: screen tiles across and up, and depth slices.
constexpr int kClusterTilesX = 16;
constexpr int kClusterTilesY = 9;
constexpr int kClusterSlices = 24;
constexpr int kClusterCount = kClusterTilesX * kClusterTilesY * kClusterSlices;

// The slices grow exponentially with depth between these two, which sets how thin they are where most lights are. The
// first slice also covers everything nearer, and the last everything farther.
constexpr float kFirstSliceDepth = 2.0f;
constexpr float kLastSliceDepth = 250.0f;

// The Frame's budgets. Over either, the most important lights are kept (BuildLightClusters).
constexpr int kMaxVisibleLights = 512;
constexpr int kMaxLightsPerCluster = 64;

// The camera as the clusters see it.
struct ClusterView {
	glm::mat4 view{1.0f}; // world to view space; the camera looks along -Z
	glm::vec3 position{0.0f};
	bool orthographic = false;
	// Half the view's width and height: at depth 1 for a perspective camera, at every depth for an orthographic one.
	glm::vec2 half_extent{1.0f};
};

// The clusters' view of `view`. Its projection gives only the view's shape (field of view or size, and aspect); the
// clusters span the clip planes, kClipNear to kClipFar, whatever planes the projection was built with.
[[nodiscard]] ClusterView MakeClusterView(const View& view);

// How a fragment finds its slice: floor(log(view depth) * scale + bias), clamped to the grid.
struct ClusterSliceMapping {
	float scale = 0.0f;
	float bias = 0.0f;
};
[[nodiscard]] ClusterSliceMapping SliceMapping();

// A cluster's entries in LightClusters::indices.
struct ClusterRange {
	uint32_t first = 0;
	uint32_t count = 0;
};

// One Frame's clustered lights. Reuse one instance across Frames to reuse its buffers.
struct LightClusters {
	std::vector<RenderLight> lights;    // the kept point and spot lights, most important first
	std::vector<ClusterRange> clusters; // kClusterCount, at x + kClusterTilesX * (y + kClusterTilesY * slice)
	std::vector<uint16_t> indices;      // into `lights`, each cluster's most important first

	int dropped = 0;         // lights in view but over kMaxVisibleLights
	int cluster_dropped = 0; // cluster entries over kMaxLightsPerCluster, summed over the clusters

	std::vector<uint32_t> order; // scratch: SortLightsByImportance's result
	std::vector<uint16_t> slots; // scratch: kMaxLightsPerCluster per cluster, before compaction into `indices`
};

// Fills `order` with the indices into `lights` of every point or spot light that gives light (non-zero intensity, a range above
// 0), most important first: intensity over squared distance to `eye`, ties broken by Key(). Over the unculled list, so
// the same lights and eye always give the same order whatever order the lights come in, and a still view never flickers.
// The one importance order every light budget picks from (ADR 0009).
void SortLightsByImportance(std::span<const RenderLight> lights, glm::vec3 eye, std::vector<uint32_t>& order);

// Fills `out` from the Frame's lights, taking them in SortLightsByImportance's order. A light whose `range` sphere
// misses the view is left out and uses none of the budget. A spot light counts as its whole sphere.
void BuildLightClusters(std::span<const RenderLight> lights, const ClusterView& view, LightClusters& out);

// Which light budgets a Renderer has logged as exceeded. Keep one across Frames.
struct LightBudgetWarnings {
	bool visible = false;
	bool cluster = false;
};

// Puts the Frame's light counts in `stats` (lights, lights_visible, lights_dropped, lights_cluster_dropped) from its
// `lights` and the `clusters` built from them, and logs each budget the Frame exceeded: once, and again only after a
// Frame has held few enough lights to fit it.
void ReportLightClusters(
	std::span<const RenderLight> lights,
	const LightClusters& clusters,
	RenderStats& stats,
	LightBudgetWarnings& warned
);

} // namespace engine::render
