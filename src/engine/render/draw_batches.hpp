#pragma once

#include <compare>
#include <cstdint>
#include <map>
#include <span>
#include <vector>

#include <flecs.h>

#include "engine/gfx/shaders/surface_pipeline_key.hpp"
#include "shape_mesh.hpp"
#include "skin_regions.hpp"

// Grouping a view's draws into instanced draw calls, on the CPU.
namespace engine::render {

// What one draw of a unit shape or mesh part draws with and draws, bar its instance data. Equal ones share an instanced
// draw call, whatever their materials: each instance reads its own block. `group` stands for the material group it
// binds. A mesh part has its mesh Asset in `mesh` (0 for a unit shape, drawn as `shape`). A posed model's part has its
// model's region of the posed-vertex pool in `posed` (vertex_count 0 for none: the mesh's own streams).
struct SurfaceDraw {
	gfx::SurfacePipelineKey key{};
	uint32_t group{0};
	UnitShape shape{UnitShape::Cube};
	flecs::entity_t mesh{0};
	uint32_t part{0};
	SkinRegion posed{};

	auto operator<=>(const SurfaceDraw&) const = default;
};

// order[first, first + count): draws that share one instanced draw call.
struct DrawRun {
	uint32_t first{0};
	uint32_t count{0};
};

// Batches one view's draws at a time. Holds only scratch memory, kept from call to call.
class DrawBatcher {
public:
	// Appends the indices of draws[first, end) to `order`, one batch's together, in list order within it, and a run per
	// batch to `runs`. `order` holds `first` indices going in.
	void Append(
		std::span<const SurfaceDraw> draws,
		uint32_t first,
		std::vector<uint32_t>& order,
		std::vector<DrawRun>& runs
	);

private:
	std::map<SurfaceDraw, uint32_t> batches_; // each batch's count, then its next place in the order
	std::vector<uint32_t*> drawBatch_;        // each draw's entry in batches_
};

} // namespace engine::render
