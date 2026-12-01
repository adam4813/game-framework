#include "uniform_grid_2d.hpp"

#include <cassert>

namespace engine::spatial {

void UniformGrid2D::Resize(const float cellSize, const float halfExtent) {
	assert(cellSize > 0.0F && halfExtent > 0.0F);
	cellSize_ = cellSize;
	halfExtent_ = halfExtent;
	cellsPerSide_ = std::max(1, static_cast<int>(std::ceil(2.0F * halfExtent / cellSize)));
	const size_t cellCount = static_cast<size_t>(cellsPerSide_) * static_cast<size_t>(cellsPerSide_);
	cellStart_.assign(cellCount + 1, 0);
	cursor_.assign(cellCount, 0);
	maxRadius_ = 0.0F;
	pending_.clear();
	entries_.clear();
}

void UniformGrid2D::Clear() {
	pending_.clear();
	entries_.clear();
	std::ranges::fill(cellStart_, 0);
	maxRadius_ = 0.0F;
}

void UniformGrid2D::Add(const std::uint64_t entity, const glm::vec2 position, const float radius) {
	pending_.push_back({.entity = entity, .position = position, .radius = radius});
}

void UniformGrid2D::Rebuild() {
	if (cellsPerSide_ == 0) {
		return;
	}
	std::ranges::fill(cellStart_, 0);
	maxRadius_ = 0.0F;
	const auto cellOf = [this](const GridEntry& entry) {
		return static_cast<size_t>(CellCoord(entry.position.y) * cellsPerSide_ + CellCoord(entry.position.x));
	};

	// Count each cell into the slot after it, then prefix-sum so cellStart_[c] is where cell c begins.
	for (const GridEntry& entry : pending_) {
		++cellStart_[cellOf(entry) + 1];
		maxRadius_ = std::max(maxRadius_, entry.radius);
	}
	for (size_t c = 1; c < cellStart_.size(); ++c) {
		cellStart_[c] += cellStart_[c - 1];
	}

	entries_.resize(pending_.size());
	std::copy(cellStart_.begin(), cellStart_.end() - 1, cursor_.begin());
	for (const GridEntry& entry : pending_) {
		entries_[static_cast<size_t>(cursor_[cellOf(entry)]++)] = entry;
	}
}

} // namespace engine::spatial
