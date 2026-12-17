#include "skin_regions.hpp"

#include <algorithm>
#include <bit>

namespace engine::render {

namespace {

// The pool's first size in vertices (about 98 KB of posed vertices at 24 bytes each), so small scenes never grow it.
constexpr uint32_t kInitialVertices = 4096;

} // namespace

void SkinRegions::Sync(
	const std::span<const SkinPose> skins,
	const VertexCountOf& vertex_count,
	std::vector<SkinJob>& jobs
) {
	jobs.clear();
	// What each model needs this Frame: its first skins entry, its mesh and that mesh's vertex count.
	struct Wanted {
		uint32_t skin{0};
		uint32_t vertices{0};
	};
	std::map<flecs::entity_t, Wanted> wanted;
	for (uint32_t i = 0; i < skins.size(); ++i) {
		const SkinPose& skin = skins[i];
		if (skin.joint_count == 0) continue;
		const uint32_t vertices = vertex_count(skin.mesh);
		if (vertices == 0) continue;
		wanted.try_emplace(skin.entity, Wanted{.skin = i, .vertices = vertices});
	}

	// Gone, posing another mesh, or its mesh uploaded again at another size: its region is freed (it gets one of the
	// right size below).
	for (auto it = owned_.begin(); it != owned_.end();) {
		const auto want = wanted.find(it->first);
		if (want == wanted.end()
			|| skins[want->second.skin].mesh != it->second.mesh
			|| want->second.vertices != it->second.region.vertex_count) {
			Give(it->second.region);
			it = owned_.erase(it);
		}
		else {
			++it;
		}
	}

	// New regions, in entity order. One that doesn't fit grows the pool for it and every one still to come.
	std::vector<flecs::entity_t> pending;
	uint32_t pending_vertices = 0;
	for (const auto& [entity, want] : wanted) {
		if (owned_.contains(entity)) continue;
		pending.push_back(entity);
		pending_vertices += want.vertices;
	}
	for (const flecs::entity_t entity : pending) {
		const Wanted& want = wanted.at(entity);
		uint32_t first = 0;
		if (!Take(want.vertices, first)) {
			Grow(pending_vertices);
			Take(want.vertices, first); // the grown pool's free run at its end holds every pending region
		}
		pending_vertices -= want.vertices;
		owned_[entity] = {
			.region = {.first_vertex = first, .vertex_count = want.vertices},
			.mesh = skins[want.skin].mesh,
		};
	}

	for (auto& [entity, owned] : owned_) {
		const Wanted& want = wanted.at(entity);
		const uint32_t version = skins[want.skin].pose_version;
		if (owned.posed && owned.pose_version == version) continue;
		owned.posed = true;
		owned.pose_version = version;
		jobs.push_back({.skin = want.skin, .region = owned.region});
	}
	std::ranges::sort(jobs, {}, &SkinJob::skin);
}

const SkinRegion* SkinRegions::Find(const flecs::entity_t entity) const {
	const auto it = owned_.find(entity);
	return it != owned_.end() ? &it->second.region : nullptr;
}

void SkinRegions::Invalidate() {
	for (auto& [entity, owned] : owned_) {
		owned.posed = false;
	}
}

bool SkinRegions::Take(const uint32_t count, uint32_t& first) {
	for (auto it = free_.begin(); it != free_.end(); ++it) {
		if (it->vertex_count < count) continue;
		first = it->first_vertex;
		it->first_vertex += count;
		it->vertex_count -= count;
		if (it->vertex_count == 0) {
			free_.erase(it);
		}
		return true;
	}
	return false;
}

void SkinRegions::Give(const SkinRegion region) {
	if (region.vertex_count == 0) return;
	const auto at = std::ranges::lower_bound(free_, region.first_vertex, {}, &SkinRegion::first_vertex);
	auto it = free_.insert(at, region);
	// Merge with the run after, then the run before.
	if (const auto next = it + 1; next != free_.end() && it->first_vertex + it->vertex_count == next->first_vertex) {
		it->vertex_count += next->vertex_count;
		free_.erase(next);
	}
	if (it != free_.begin()) {
		const auto previous = it - 1;
		if (previous->first_vertex + previous->vertex_count == it->first_vertex) {
			previous->vertex_count += it->vertex_count;
			free_.erase(it);
		}
	}
}

void SkinRegions::Grow(const uint32_t needed) {
	uint32_t used = 0;
	for (auto& [entity, owned] : owned_) {
		owned.region.first_vertex = used;
		owned.posed = false; // the grown buffer is new: nothing in it is posed
		used += owned.region.vertex_count;
	}
	capacity_ = std::bit_ceil(std::max(used + needed, std::max(kInitialVertices, capacity_ + 1)));
	free_ = {{.first_vertex = used, .vertex_count = capacity_ - used}};
}

} // namespace engine::render
