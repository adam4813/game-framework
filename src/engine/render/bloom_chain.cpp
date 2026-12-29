#include "bloom_chain.hpp"

#include <algorithm>
#include <bit>
#include <cmath>

namespace engine::render {

namespace {
constexpr int kSizes = 6;                  // sizes of blur: fewer is cheaper and glows less wide
constexpr float kReferenceHeight = 720.0F; // the target height at which the largest of them is the first mip
} // namespace

BloomChain BloomChainOf(const uint32_t width, const uint32_t height) {
	const float doublings = std::log2(static_cast<float>(std::max(height, 1U)) / kReferenceHeight);
	const int extra = static_cast<int>(std::lround(doublings));
	const int most = std::bit_width(std::max(std::min(width, height) / 2, 1U)); // down to one texel
	BloomChain chain;
	chain.mips = static_cast<uint32_t>(std::clamp(kSizes + extra, 1, most));
	chain.first = std::min(static_cast<uint32_t>(std::max(extra, 0)), chain.mips - 1);
	chain.radius = std::exp2(doublings - static_cast<float>(extra));
	chain.missing = static_cast<uint32_t>(std::clamp(-extra, 0, kSizes - 1));
	return chain;
}

float BloomBlend(const BloomChain& chain, const uint32_t mip) {
	const uint32_t smaller = chain.mips - 1 - mip;
	const uint32_t own = mip == chain.first ? 1 + chain.missing : 1;
	return static_cast<float>(smaller) / static_cast<float>(smaller + own);
}

} // namespace engine::render
