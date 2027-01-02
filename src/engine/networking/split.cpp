#include "split.hpp"

#include <algorithm>

#include "handshake.hpp"
#include "value_codec.hpp"

namespace engine::networking {

std::vector<std::vector<std::byte>>
Split(const std::span<const std::byte> frame, const std::uint32_t about, const std::size_t largest) {
	const std::size_t room = largest - kPieceHeader;
	std::vector<std::vector<std::byte>> pieces;
	pieces.reserve(frame.size() / room + 1);
	for (std::size_t offset = 0; offset < frame.size(); offset += room) {
		const auto part = frame.subspan(offset, std::min(room, frame.size() - offset));
		std::vector<std::byte>& piece = pieces.emplace_back();
		piece.reserve(kPieceHeader + part.size());
		piece.push_back(static_cast<std::byte>(FrameKind::Piece));
		AppendUint32(piece, about);
		AppendUint32(piece, static_cast<std::uint32_t>(frame.size()));
		AppendUint32(piece, static_cast<std::uint32_t>(offset));
		piece.insert(piece.end(), part.begin(), part.end());
	}
	return pieces;
}

std::expected<std::optional<std::vector<std::byte>>, std::string> Joiner::Take(std::span<const std::byte> body) {
	const auto about = TakeUint32(body);
	const auto size = TakeUint32(body);
	const auto offset = TakeUint32(body);
	if (!offset || body.empty() || *offset >= *size || body.size() > *size - *offset) {
		return std::unexpected("a piece from the Server doesn't decode");
	}
	auto found = open_.find(*about);
	if (*offset == 0) {
		std::size_t held = *size;
		for (const auto& [other, partial] : open_) {
			held += other == *about ? 0 : partial.size;
		}
		if (held > kMaxSplitBytes || (found == open_.end() && open_.size() >= kMaxOpenSplits)) {
			return std::unexpected("the Server sent more in pieces than is accepted");
		}
		found = open_.insert_or_assign(*about, Partial{.size = *size}).first;
	}
	else if (found == open_.end()) {
		return std::nullopt; // of a frame that was dropped
	}
	Partial& partial = found->second;
	if (partial.size != *size || partial.bytes.size() != *offset) {
		return std::unexpected("a piece from the Server is out of place");
	}
	partial.bytes.insert(partial.bytes.end(), body.begin(), body.end());
	if (partial.bytes.size() < partial.size) {
		return std::nullopt;
	}
	std::vector<std::byte> whole = std::move(partial.bytes);
	open_.erase(found);
	return whole;
}

} // namespace engine::networking
