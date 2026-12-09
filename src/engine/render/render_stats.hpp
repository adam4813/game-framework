#pragma once

namespace engine::render {

// Singleton: what the Renderer did with the last Frame, for the stats overlays and profiler plots. App copies it from
// the Renderer after each Render; it stays zero in a world with no Renderer.
struct RenderStats {
	int batched{0};       // unit meshes and model parts the opaque batch drew, after culling (a capsule counts three)
	int culled{0};        // items outside the view
	int draw_calls{0};    // GL draw calls the batch issued
	int instances{0};     // instances the batch drew
	double group_ms{0.0}; // CPU time grouping/sorting the batch
	double draw_ms{0.0};  // CPU time issuing the batch's draws
	// `batched` by shape.
	int batched_quads{0};
	int batched_cubes{0};
	int batched_spheres{0};
	int batched_capsules{0};
	int batched_meshes{0}; // model parts
	// Point lights.
	int lights{0};                 // in the Frame
	int lights_visible{0};         // evaluated this Frame
	int lights_dropped{0};         // in view but over the Frame's budget
	int lights_cluster_dropped{0}; // light entries over the per-cluster budget, summed over the clusters
	double light_cluster_ms{0.0};  // CPU time culling the lights and building the cluster lists
};

} // namespace engine::render
