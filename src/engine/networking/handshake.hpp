#pragma once

// Internal to the networking module: what travels on the reliable Lane besides a Message's own bytes.
//
// Until the Welcome, each frame is [protocol version u32][kind u8][body]. The Refused body's layout never changes, so
// mismatched builds can always tell each other why. After the Welcome both ends are the same build, and a frame is
// [kind u8][body].

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "networking_components.hpp"

namespace engine::networking {

// Change it when any format here changes.
inline constexpr std::uint32_t kProtocolVersion = 1;

enum class FrameKind : std::uint8_t {
	Join = 1,
	Welcome = 2,
	Refused = 3,
	LevelReady = 4,
	Message = 5,
};

// What a Server tells a joiner it accepts.
struct Welcome {
	std::uint32_t tickRate{0};
	std::uint32_t sendInterval{0};
	MessageEncoding encoding{MessageEncoding::Binary};
	std::string level;
};

struct HandshakeFrame {
	std::uint32_t version{0};
	FrameKind kind{FrameKind::Join};
	std::span<const std::byte> body;
};

struct JoinRequest {
	std::uint64_t fingerprint{0};
	std::span<const std::byte> joinData; // in the binary encoding
};

std::vector<std::byte> EncodeJoinRequest(std::uint64_t fingerprint, std::span<const std::byte> joinData);
std::vector<std::byte> EncodeWelcome(const Welcome& welcome);
std::vector<std::byte> EncodeRefused(std::string_view reason);

// Each takes any bytes at all and returns nothing for those that don't fit.
std::optional<HandshakeFrame> DecodeHandshake(std::span<const std::byte> bytes);
std::optional<JoinRequest> DecodeJoinRequest(std::span<const std::byte> body);
std::optional<Welcome> DecodeWelcome(std::span<const std::byte> body);
std::optional<std::string> DecodeRefused(std::span<const std::byte> body);

} // namespace engine::networking
