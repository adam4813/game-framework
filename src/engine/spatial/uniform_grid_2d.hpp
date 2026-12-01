#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace engine::spatial {

// One circle in a UniformGrid2D: an opaque entity id (a flecs entity_t, or any id the game wants back),
// a position and a radius.
struct GridEntry {
	std::uint64_t entity{0};
	glm::vec2 position{0.0F};
	float radius{0.0F};
};

// A uniform grid over the square [-half_extent, half_extent] on both axes, for "what is near this point" queries
// over hundreds of moving circles without comparing every pair. A plain class with no ECS: a game holds one
// (typically in a singleton) and owns the system that refills it each frame:
//
//   grid.Clear();
//   for each agent: grid.Add(id, position, radius);
//   grid.Rebuild();
//   grid.ForEachNear(point, range, [&](const GridEntry& e) { /* check the exact distance */ });
//
// Positions outside the square clamp to the edge cells, so they are still found and never index out of range.
// Buffers keep their capacity across frames, so after warm-up a refill allocates nothing.
class UniformGrid2D {
public:
	// Sizes the grid and drops all entries. Requires cellSize > 0 and halfExtent > 0. Call once before the
	// first Add; calling it again re-sizes the grid.
	void Resize(float cellSize, float halfExtent);

	// Drops all entries, keeping buffer capacity. Queries return nothing until the next Rebuild.
	void Clear();

	// Queues an entry for the next Rebuild.
	void Add(std::uint64_t entity, glm::vec2 position, float radius);

	// Sorts the queued entries into cells (a counting sort), so queries see them. Reuses its buffers.
	void Rebuild();

	// Calls fn(const GridEntry&) once for every entry that may overlap the circle of radius `range` around
	// `point`: every entry in the cells covering the square of half-size `range + MaxRadius()`. That widening
	// reaches a large entry whose center lies in a farther cell. It's a superset of the true overlaps, so
	// callers check the exact distance. Visits entries from the last Rebuild only.
	template<typename Fn>
	void ForEachNear(const glm::vec2 point, const float range, Fn&& fn) const {
		if (cellsPerSide_ == 0) {
			return;
		}
		const float reach = range + maxRadius_;
		const int x0 = CellCoord(point.x - reach);
		const int x1 = CellCoord(point.x + reach);
		const int y0 = CellCoord(point.y - reach);
		const int y1 = CellCoord(point.y + reach);
		for (int y = y0; y <= y1; ++y) {
			// Cells of one row are consecutive, so a row span is one contiguous run of entries.
			const size_t rowStart = static_cast<size_t>(y) * static_cast<size_t>(cellsPerSide_);
			const int first = cellStart_[rowStart + static_cast<size_t>(x0)];
			const int last = cellStart_[rowStart + static_cast<size_t>(x1) + 1];
			for (int i = first; i < last; ++i) {
				fn(entries_[static_cast<size_t>(i)]);
			}
		}
	}

	[[nodiscard]] float CellSize() const { return cellSize_; }
	[[nodiscard]] float HalfExtent() const { return halfExtent_; }
	[[nodiscard]] int CellsPerSide() const { return cellsPerSide_; }
	// Largest radius among the entries of the last Rebuild.
	[[nodiscard]] float MaxRadius() const { return maxRadius_; }
	// Entries of the last Rebuild.
	[[nodiscard]] size_t Size() const { return entries_.size(); }
	// Pointer to the sorted entries; stable while Rebuild reuses capacity. For tests of buffer reuse.
	[[nodiscard]] const GridEntry* Data() const { return entries_.data(); }

	// Cell index along one axis for a world coordinate, clamped into [0, CellsPerSide() - 1]. Non-finite
	// values clamp too.
	[[nodiscard]] int CellCoord(const float value) const {
		const float cell = std::floor((value + halfExtent_) / cellSize_);
		if (!(cell > 0.0F)) { // also true for NaN
			return 0;
		}
		return static_cast<int>(std::min(cell, static_cast<float>(cellsPerSide_ - 1)));
	}

private:
	float cellSize_{1.0F};
	float halfExtent_{0.0F};
	int cellsPerSide_{0};
	float maxRadius_{0.0F};
	std::vector<int> cellStart_;     // entries of cell c are entries_[cellStart_[c] .. cellStart_[c + 1])
	std::vector<GridEntry> entries_; // sorted by cell
	std::vector<GridEntry> pending_; // unsorted, filled by Add
	std::vector<int> cursor_;        // write position per cell during Rebuild
};

} // namespace engine::spatial
