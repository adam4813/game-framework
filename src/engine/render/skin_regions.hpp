#pragma once

#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <vector>

#include "render_frame.hpp"

// Where each skinned model's posed vertices live, worked out on the CPU (render phase 2, #149 section 7). One pooled
// buffer holds them; each model owns a region of it, keyed by its entity (with generation) and freed once the model is
// no longer in the Frame's skins. The compute pass poses a model only when its region is new or its pose version
// moved, so a paused model costs nothing. Counted in vertices: the Renderer turns them into bytes.
namespace engine::render {

// A run of the pool: `vertex_count` posed vertices from `first_vertex`.
struct SkinRegion {
	uint32_t first_vertex{0};
	uint32_t vertex_count{0};

	auto operator<=>(const SkinRegion&) const = default;
};

// One model the compute pass poses this Frame: RenderFrame::skins[skin], into `region`.
struct SkinJob {
	uint32_t skin{0};
	SkinRegion region{};
};

class SkinRegions {
public:
	// How many posed vertices a mesh Asset needs: its vertex count once it is uploaded with a skin, else 0 (its model
	// then draws its mesh's own streams, in the bind pose).
	using VertexCountOf = std::function<uint32_t(flecs::entity_t mesh)>;

	// Brings the pool to the Frame's `skins`. Each posed skin (joint_count above 0) whose mesh needs vertices keeps or
	// gets a region; every other region is freed, and so is one whose mesh or vertex count changed. `jobs` is refilled
	// with the skins to pose: a new region, a new pose version, or every region after Invalidate or after the pool grew
	// (its new buffer holds nothing posed yet). A skin listed twice for one entity is posed once, as its first entry.
	void Sync(std::span<const SkinPose> skins, const VertexCountOf& vertex_count, std::vector<SkinJob>& jobs);

	// The region `entity`'s model owns, or null for none.
	[[nodiscard]] const SkinRegion* Find(flecs::entity_t entity) const;

	// How many posed vertices the pool's buffer must hold. It only grows, and growing repacks every region.
	[[nodiscard]] uint32_t Capacity() const { return capacity_; }

	// Poses every region again at the next Sync: after a lost device, or a Frame whose compute pass didn't run.
	void Invalidate();

private:
	struct Owned {
		SkinRegion region{};
		flecs::entity_t mesh{0};
		uint32_t pose_version{0};
		bool posed{false};
	};

	// The first free run of `count` vertices, taken from the free list; false when none is long enough.
	bool Take(uint32_t count, uint32_t& first);
	// Returns `region` to the free list, merged with the free runs beside it.
	void Give(SkinRegion region);
	// Grows the pool to hold `needed` vertices more than its regions hold now, and packs every region from 0.
	void Grow(uint32_t needed);

	std::map<flecs::entity_t, Owned> owned_;
	std::vector<SkinRegion> free_; // by first_vertex, adjacent runs merged
	uint32_t capacity_{0};
};

} // namespace engine::render
