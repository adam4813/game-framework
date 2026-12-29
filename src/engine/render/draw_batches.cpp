#include "draw_batches.hpp"

#include <ranges>
#include <utility>

namespace engine::render {

void DrawBatcher::Append(
	const std::span<const SurfaceDraw> draws,
	const uint32_t first,
	std::vector<uint32_t>& order,
	std::vector<DrawRun>& runs
) {
	// A counting sort: a view has few batches however many draws, so this beats comparing and moving the draws.
	batches_.clear();
	drawBatch_.clear();
	for (size_t i = first; i < draws.size(); ++i) {
		// Neighbors usually share a batch (extraction walks one table at a time), so the last one saves a lookup.
		uint32_t* batch = nullptr;
		if (i > first && draws[i] == draws[i - 1]) {
			batch = drawBatch_.back();
		}
		else {
			batch = &batches_.try_emplace(draws[i], 0).first->second;
		}
		++*batch;
		drawBatch_.push_back(batch);
	}
	uint32_t next = first;
	for (uint32_t& batch : batches_ | std::views::values) {
		const uint32_t count = std::exchange(batch, next); // its count becomes where its first draw goes
		runs.push_back({.first = next, .count = count});
		next += count;
	}
	order.resize(draws.size());
	for (auto i = first; i < draws.size(); ++i) {
		order[(*drawBatch_[i - first])++] = i;
	}
}

} // namespace engine::render
