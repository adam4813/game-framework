#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "render_frame.hpp"

namespace engine::render {

// What changed among the Frame's shadow casters since the last Frame compared. Draws are indices into
// RenderFrame::draws; bounds are those of the last Frame, where the caster's old shadow still lies.
struct DrawChanges {
	struct Moved {
		uint32_t draw{0};
		DrawBounds old_bounds{};
	};
	struct Removed {
		flecs::entity_t entity{0};
		uint32_t part{0};
		DrawBounds old_bounds{};
	};
	// Nothing was compared (the first Frame, or one after InvalidateAll): every caster is in `added`, and what was there
	// before is unknown.
	bool everything{false};
	std::vector<uint32_t> added;
	std::vector<Moved> moved;
	std::vector<Removed> removed;
};

// Compares each Frame's shadow casters with the last one's. It works on the RenderFrame alone, since a Renderer never
// sees the world. No GPU calls.
//
// A caster is known by its entity (with generation), part and shape. It moved when anything that shapes its shadow
// differs, with no tolerance: its transform, size, mesh or the mesh's version, pose, bounds or flags, or what its
// material casts with (for a cutout, the texture, its version and the cutoff; a surface shader's own inputs too), never
// where its material lies in the Frame's list. When in doubt it moved: two casters known by one name are removed and
// added each Frame, and one whose shader moves its vertices always moved.
class DrawTracker {
public:
	// Whether a surface shader's vertex_offset moves vertices, in a way the Frame doesn't show.
	using MovesVertices = std::function<bool(flecs::entity_t shader)>;

	// What changed since the last Diff. Valid until the next call.
	const DrawChanges& Diff(const RenderFrame& frame, const MovesVertices& moves_vertices);

	// Forgets every Frame seen.
	void InvalidateAll();

private:
	// What a material casts with, as one number, and whether its shader moves vertices.
	struct CastMaterial {
		uint64_t key{0};
		bool moves_vertices{false};
	};
	struct Key {
		flecs::entity_t entity{0};
		uint32_t part{0};
		DrawShape shape{DrawShape::Mesh};
		bool operator==(const Key&) const = default;
	};
	struct KeyHash {
		size_t operator()(const Key& key) const;
	};
	// Everything compared of a caster.
	struct State {
		glm::mat4 transform{1.0F};
		glm::vec3 shape_size{0.0F};
		glm::vec4 bounds{0.0F}; // center, radius
		flecs::entity_t mesh{0};
		uint64_t mesh_stamp{0};
		uint64_t pose{0};     // its version + 1, 0 for none
		uint64_t material{0}; // CastMaterial::key
		uint32_t flags{0};
		bool operator==(const State&) const = default;
	};
	struct Slot {
		Key key;
		State state;
		uint64_t seen{0};     // the Diff that last found it
		uint32_t position{0}; // its place in order_
	};

	void StampAssets(const RenderFrame& frame);
	[[nodiscard]] uint64_t StampOf(flecs::entity_t asset) const;
	[[nodiscard]] CastMaterial
	CastMaterialOf(const RenderFrame& frame, const DrawItem& item, const MovesVertices& moves_vertices);
	// The slot of `key`, or null. `next` is where in order_ it is expected, and becomes where the one after it is.
	[[nodiscard]] Slot* Find(const Key& key, size_t& next);
	void Add(const Key& key, const State& state);

	std::vector<Slot> slots_;
	std::vector<uint32_t> free_;                           // unused slots
	std::unordered_map<Key, uint32_t, KeyHash> index_;     // every used slot
	std::vector<uint32_t> order_;                          // the last Frame's slots, in its draws' order
	std::vector<uint32_t> nextOrder_;                      // scratch: this Frame's
	std::vector<DrawChanges::Removed> repeated_;           // the last Frame's casters whose key another one had
	uint64_t pass_{0};                                     // 0 when there is no last Frame
	std::unordered_map<flecs::entity_t, uint64_t> stamps_; // scratch: the Frame's textures and meshes, by content
	std::unordered_map<uint64_t, CastMaterial> materials_; // scratch: by (material, part_material)
	DrawChanges changes_;
};

} // namespace engine::render
