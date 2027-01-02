#pragma once

// Internal to the networking module: what travels on the reliable Lane besides a Message's own bytes.
//
// Until the Welcome, each frame is [protocol version u32][kind u8][body]. The Refused body's layout never changes, so
// mismatched builds can always tell each other why. After the Welcome both ends are the same build, and a frame is
// [kind u8][body].
//
// Bodies after the Welcome: Message, its bytes; LevelReady, the number of the Level the Client has loaded [u32]; Level,
// [number u32][name]; Goodbye, why the sender is closing [kind u32][text]; KeepAlive, nothing. Spawn, Bind, Destroy,
// Detach, State and Confirm are replication's (replication.hpp); State and Confirm travel on the unreliable Lane.
// Change is an Ordered component's (ordered.hpp). Piece is part of a frame too large for one Message (split.hpp).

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
	Goodbye = 6,
	KeepAlive = 7,
	Level = 8,
	Spawn = 9,
	Destroy = 10, // [Network Id u32]
	State = 11,
	Confirm = 12, // [tick u32]
	Bind = 13,
	Release = 14, // [Network Id u32]: forget the id, and keep the entity
	Piece = 15,
	Change = 16,
	Detach = 17, // [tick u32][entity]: where it is now, as something it may be under here is about to be destroyed
	Keep = 18,   // [anchor u32][path]: as Detach, for one there without a Network Id: set it down at the world's root
};

// What a Server tells a joiner it accepts.
struct Welcome {
	std::uint32_t tickRate{0};
	std::uint32_t sendInterval{0};
	MessageEncoding encoding{MessageEncoding::Binary};
	std::string level;
	std::uint32_t levelNumber{0};
};

// Why a Session is over, as the side that ends it tells the other.
struct Goodbye {
	NetworkFailure kind{NetworkFailure::None};
	std::string text;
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

// A text longer than 1 KiB is cut short.
std::vector<std::byte> EncodeGoodbye(NetworkFailure kind, std::string_view text);
// One announcement of a Level, and its number.
struct LevelNews {
	std::uint32_t number{0};
	std::string name;
};

std::vector<std::byte> EncodeLevel(const LevelNews& level);
std::vector<std::byte> EncodeLevelReady(std::uint32_t levelNumber);

// Each takes any bytes at all and returns nothing for those that don't fit.
std::optional<HandshakeFrame> DecodeHandshake(std::span<const std::byte> bytes);
std::optional<JoinRequest> DecodeJoinRequest(std::span<const std::byte> body);
std::optional<Welcome> DecodeWelcome(std::span<const std::byte> body);
std::optional<std::string> DecodeRefused(std::span<const std::byte> body);
std::optional<Goodbye> DecodeGoodbye(std::span<const std::byte> body);
std::optional<LevelNews> DecodeLevel(std::span<const std::byte> body);
std::optional<std::uint32_t> DecodeLevelReady(std::span<const std::byte> body);

} // namespace engine::networking
