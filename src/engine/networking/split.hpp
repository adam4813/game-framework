#pragma once

// Internal to the networking module: a reliable frame too large for one Message, sent as pieces and put together again.
// It knows nothing of what is in a frame. Pieces of one frame arrive in order, as the reliable Lane keeps it, but other
// frames may travel between them.
//
// A piece is [kind u8][about u32][size of the whole u32][offset u32][bytes].

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace engine::networking {

// The largest frame that is split, and the most that is held of the frames partly received.
inline constexpr std::size_t kMaxSplitBytes = 16 * 1024 * 1024;
inline constexpr std::size_t kMaxOpenSplits = 8;
inline constexpr std::size_t kPieceHeader = 1 + 3 * sizeof(std::uint32_t);

// The pieces of `frame`, each of at most `largest` bytes, which is more than kPieceHeader. `about` says what the frame
// concerns, so that the receiver can drop it part way: at most one frame about the same thing is being sent at a time.
std::vector<std::vector<std::byte>> Split(std::span<const std::byte> frame, std::uint32_t about, std::size_t largest);

class Joiner {
public:
	// Takes the body of a piece, from any bytes at all. The whole frame once the last has arrived, nothing before. The
	// pieces left of a dropped frame are ignored. The error is why the sender can't be believed any more.
	std::expected<std::optional<std::vector<std::byte>>, std::string> Take(std::span<const std::byte> body);

	// Forgets the frame partly received about `about`, if there is one.
	void Drop(const std::uint32_t about) { open_.erase(about); }

private:
	struct Partial {
		std::size_t size{0};
		std::vector<std::byte> bytes; // grows as pieces arrive, whatever the size claimed
	};
	std::map<std::uint32_t, Partial> open_;
};

} // namespace engine::networking
