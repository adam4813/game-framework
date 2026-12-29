#pragma once

#include <cstdint>

namespace engine::render {

// SplitMix64's finalizer: spreads a number over 64 bits, so sums and chains of them rarely collide.
[[nodiscard]] constexpr uint64_t Mix(uint64_t value) {
	value += 0x9E3779B97F4A7C15ULL;
	value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
	value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
	return value ^ (value >> 31U);
}

} // namespace engine::render
