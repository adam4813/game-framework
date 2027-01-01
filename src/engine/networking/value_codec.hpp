#pragma once

// Internal to the networking module: reflected values to bytes and back, in the two encodings. A value is a component
// type id and a pointer to it; Messages and replicated components encode the same way.
//
// Decoding takes any bytes at all: it returns an error and never throws, allocates no more than the input can justify,
// and may leave `value` half written, so decode into a fresh default-constructed value and use it only on success.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>
#include <nlohmann/json.hpp>

namespace engine::networking {

enum class MessageEncoding : int {
	Binary, // little-endian and fixed width, independent of struct layout
	Json,   // for reading by people: field names, and enums by name
};

// How deeply structs, arrays and lists may nest.
inline constexpr int kMaxValueDepth = 32;

// Whether every reflected field of `type` can be encoded. The error names the first that can't.
std::expected<void, std::string> CheckEncodable(const flecs::world& world, flecs::entity_t type);

// Appends `value` to `out`. Fails for a value the decoder would refuse: an enum value with no constant, or lists
// nested beyond kMaxValueDepth. `out` is then half written.
std::expected<void, std::string>
EncodeBinary(const flecs::world& world, flecs::entity_t type, const void* value, std::vector<std::byte>& out);

// Fills `value` from exactly `bytes`: any left over are an error.
std::expected<void, std::string>
DecodeBinary(const flecs::world& world, flecs::entity_t type, void* value, std::span<const std::byte> bytes);

std::expected<nlohmann::json, std::string>
EncodeJson(const flecs::world& world, flecs::entity_t type, const void* value);

// Unknown and missing fields are errors.
std::expected<void, std::string>
DecodeJson(const flecs::world& world, flecs::entity_t type, void* value, const nlohmann::json& json);

std::vector<std::byte> DumpJson(const nlohmann::json& json);

// Parses JSON text without exceptions, refusing nesting deeper than a value can have.
std::expected<nlohmann::json, std::string> ParseJson(std::span<const std::byte> bytes);

// The binary encoding's integers, for the framing around a value.
void AppendUint32(std::vector<std::byte>& out, std::uint32_t value);
std::optional<std::uint32_t> TakeUint32(std::span<const std::byte>& bytes);

} // namespace engine::networking
