#include "handshake.hpp"

#include "value_codec.hpp"

namespace engine::networking {

namespace {

std::vector<std::byte> Header(const FrameKind kind) {
	std::vector<std::byte> out;
	AppendUint32(out, kProtocolVersion);
	out.push_back(static_cast<std::byte>(kind));
	return out;
}

void AppendString(std::vector<std::byte>& out, const std::string_view text) {
	AppendUint32(out, static_cast<std::uint32_t>(text.size()));
	const auto bytes = std::as_bytes(std::span{text});
	out.insert(out.end(), bytes.begin(), bytes.end());
}

std::optional<std::string> TakeString(std::span<const std::byte>& bytes) {
	const auto size = TakeUint32(bytes);
	if (!size || *size > bytes.size()) {
		return std::nullopt;
	}
	std::string text(reinterpret_cast<const char*>(bytes.data()), *size);
	bytes = bytes.subspan(*size);
	return text;
}

} // namespace

std::vector<std::byte> EncodeJoinRequest(const std::uint64_t fingerprint, const std::span<const std::byte> joinData) {
	std::vector<std::byte> out = Header(FrameKind::Join);
	AppendUint32(out, static_cast<std::uint32_t>(fingerprint));
	AppendUint32(out, static_cast<std::uint32_t>(fingerprint >> 32));
	out.insert(out.end(), joinData.begin(), joinData.end());
	return out;
}

std::vector<std::byte> EncodeWelcome(const Welcome& welcome) {
	std::vector<std::byte> out = Header(FrameKind::Welcome);
	AppendUint32(out, welcome.tickRate);
	AppendUint32(out, welcome.sendInterval);
	AppendUint32(out, static_cast<std::uint32_t>(welcome.encoding));
	AppendString(out, welcome.level);
	return out;
}

std::vector<std::byte> EncodeRefused(const std::string_view reason) {
	std::vector<std::byte> out = Header(FrameKind::Refused);
	AppendString(out, reason);
	return out;
}

std::vector<std::byte> EncodeGoodbye(const NetworkFailure kind, const std::string_view text) {
	constexpr std::size_t kLongestText = 1024;
	std::vector<std::byte> out{static_cast<std::byte>(FrameKind::Goodbye)};
	AppendUint32(out, static_cast<std::uint32_t>(kind));
	AppendString(out, text.substr(0, kLongestText));
	return out;
}

std::vector<std::byte> EncodeLevel(const std::string_view level) {
	std::vector<std::byte> out{static_cast<std::byte>(FrameKind::Level)};
	AppendString(out, level);
	return out;
}

std::vector<std::byte> EncodeLevelReady(const std::uint32_t levelsReceived) {
	std::vector<std::byte> out{static_cast<std::byte>(FrameKind::LevelReady)};
	AppendUint32(out, levelsReceived);
	return out;
}

std::optional<HandshakeFrame> DecodeHandshake(std::span<const std::byte> bytes) {
	const auto version = TakeUint32(bytes);
	if (!version || bytes.empty()) {
		return std::nullopt;
	}
	return HandshakeFrame{
		.version = *version,
		.kind = static_cast<FrameKind>(bytes.front()),
		.body = bytes.subspan(1),
	};
}

std::optional<JoinRequest> DecodeJoinRequest(std::span<const std::byte> body) {
	const auto low = TakeUint32(body);
	const auto high = TakeUint32(body);
	if (!low || !high) {
		return std::nullopt;
	}
	return JoinRequest{.fingerprint = *low | (static_cast<std::uint64_t>(*high) << 32), .joinData = body};
}

std::optional<Welcome> DecodeWelcome(std::span<const std::byte> body) {
	const auto tickRate = TakeUint32(body);
	const auto sendInterval = TakeUint32(body);
	const auto encoding = TakeUint32(body);
	auto level = TakeString(body);
	if (!tickRate
		|| !sendInterval
		|| !encoding
		|| !level
		|| !body.empty()
		|| *tickRate == 0
		|| *sendInterval == 0
		|| *encoding > static_cast<std::uint32_t>(MessageEncoding::Json)) {
		return std::nullopt;
	}
	return Welcome{
		.tickRate = *tickRate,
		.sendInterval = *sendInterval,
		.encoding = static_cast<MessageEncoding>(*encoding),
		.level = std::move(*level),
	};
}

std::optional<std::string> DecodeRefused(std::span<const std::byte> body) { return TakeString(body); }

std::optional<Goodbye> DecodeGoodbye(std::span<const std::byte> body) {
	const auto kind = TakeUint32(body);
	auto text = TakeString(body);
	if (!kind || !text || !body.empty() || *kind > static_cast<std::uint32_t>(NetworkFailure::Silent)) {
		return std::nullopt;
	}
	return Goodbye{.kind = static_cast<NetworkFailure>(*kind), .text = std::move(*text)};
}

std::optional<std::string> DecodeLevel(std::span<const std::byte> body) {
	auto level = TakeString(body);
	return body.empty() ? level : std::nullopt;
}

std::optional<std::uint32_t> DecodeLevelReady(std::span<const std::byte> body) {
	const auto count = TakeUint32(body);
	return body.empty() ? count : std::nullopt;
}

} // namespace engine::networking
