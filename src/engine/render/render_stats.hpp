#pragma once

#include <string_view>
#include <vector>

namespace engine::render {

// Whether the Renderer times its passes on the GPU, and how finely.
enum class GpuTiming {
	NotSupported, // no timestamp-query on this device (or a Renderer that doesn't time its passes)
	Precise,      // native Dawn: pass costs are judged here
	Coarse,       // a browser rounds timestamps to 100 us
};

// One pass's GPU time in a Frame.
struct GpuPassTime {
	std::string_view pass; // the pass's name, from static storage (a string literal)
	double ms{0.0};
};

// Singleton: what the Renderer did with the last Frame, for the stats overlays and profiler plots. App copies it from
// the Renderer after each Render; it stays zero in a world with no Renderer.
struct RenderStats {
	GpuTiming gpu_timing{GpuTiming::NotSupported};
	// The adapter the Renderer draws on, for the debug panel's GPU line, from storage the Renderer keeps. Empty when the
	// Renderer doesn't say (a browser that names no adapter).
	std::string_view gpu_name;
	bool gpu_software{false}; // the adapter is WARP or lavapipe, which the player chose to run on anyway
	// The GPU time of each pass of the newest Frame whose timestamps came back during the last Render, up to 3 Frames
	// after it was drawn, in the order the passes ran. Empty when none came back (or GPU timing is not supported).
	std::vector<GpuPassTime> gpu_passes;

	int batched{0};       // unit meshes and model parts the opaque batch drew, after culling (a capsule counts three)
	int culled{0};        // items outside the view
	int draw_calls{0};    // draw calls for shapes, models and 3D lines, the shadow maps' and depth prepass's included
	int instances{0};     // shapes and model parts those draws drew, once per shadow map and in the depth prepass too
	double group_ms{0.0}; // CPU time grouping/sorting the batch
	double draw_ms{0.0};  // CPU time issuing the batch's draws
	// `batched` by shape.
	int batched_quads{0};
	int batched_cubes{0};
	int batched_spheres{0};
	int batched_capsules{0};
	int batched_meshes{0}; // model parts
	// Point and spot lights.
	int lights{0};                 // in the Frame
	int lights_visible{0};         // evaluated this Frame
	int lights_dropped{0};         // in view but over the Frame's budget
	int lights_cluster_dropped{0}; // light entries over the per-cluster budget, summed over the clusters
	double light_cluster_ms{0.0};  // CPU time culling the lights and building the cluster lists
	// Skinned models the skinning pass posed this Frame: those whose pose version moved or whose region is new. 0 while
	// every pose holds still (paused or stopped animations), when the Frame runs no compute pass at all.
	int skins_posed{0};
	bool environment_filtered{false}; // this Frame filtered the environment for reflections: only when it changed
	int shadow_views{0}; // shadow maps the Frame is lit with, a point light's six each; 0 when no light casts
	// The point and spot lights' maps among them drawn this Frame: 0 while nothing in them changes. The sun's always are.
	int shadow_tiles_drawn{0};
	double shadow_track_ms{0.0}; // CPU time finding out which those are; 0 when no point or spot light casts
	// Draws and passes the Frame left out because their shader or pipeline wasn't usable: still compiling (a browser
	// compiles a Frame or more later) or failed. 0 when the image holds everything the RenderFrame asked for, which is
	// what the image tests wait for.
	int draws_skipped{0};
};

} // namespace engine::render
