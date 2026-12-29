#pragma once

#include <cstdint>

namespace engine::render {

// How bloom blurs a target of some size: a chain of mips, each half the one before, the first half the target. Six sizes
// of blur glow, from the mip nearest 360 rows down to the one nearest 11, whatever the target's height, so the glow
// covers the same share of the screen. A taller target only has more mips above them.
struct BloomChain {
	uint32_t mips{1};
	uint32_t first{0};   // the largest mip that glows: what the picture is mixed with
	float radius{1.0F};  // of the tent blur, in texels: makes up for heights between two powers of two
	uint32_t missing{0}; // sizes a short target has no mip for; `first` stands in for them
};
[[nodiscard]] BloomChain BloomChainOf(uint32_t width, uint32_t height);

// The share the smaller mips, blended into one, get of `mip` (first <= mip, mip + 1 < mips) when they are blended into it:
// it leaves every size with the same share of the glow.
[[nodiscard]] float BloomBlend(const BloomChain& chain, uint32_t mip);

} // namespace engine::render
