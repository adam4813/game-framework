#pragma once

// Internal to the networking module: Latest state, and what changed in it, as data and as bytes. A replicated entity's
// state is a list of parts, each a binary blob. Nothing here knows what is in a part: deltas, history, confirmation and
// splitting all work on parts.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <flecs.h>
#include <nlohmann/json.hpp>

#include "networking_components.hpp"

namespace engine::networking {

// A kind of part, by its index in the table of PartTypes. Every build with the same fingerprint has the same table.
using PartId = std::uint32_t;

// What the wire needs to know of a kind of part.
struct PartType {
	std::string name; // for log lines
	// The size of every blob of this kind, which then travels without a length. 0 when sizes differ.
	std::size_t fixedSize{0};
	// The JSON encoding of a blob, and back. Changes are always found by comparing blobs, so both encodings send the
	// same things. `fromJson` takes any JSON at all and returns nothing for what doesn't fit.
	std::function<nlohmann::json(const flecs::world&, std::span<const std::byte>)> toJson;
	std::function<std::optional<std::vector<std::byte>>(const flecs::world&, const nlohmann::json&)> fromJson;
	// Whether a received blob is one of this kind. Left empty where applying it checks.
	std::function<bool(const flecs::world&, std::span<const std::byte>)> valid;
};

struct Part {
	PartId type{0};
	std::vector<std::byte> bytes;
	bool removed{false}; // the entity no longer has it, and `bytes` is empty

	bool operator==(const Part&) const = default;
};

// An entity's parts, in the order of their PartId.
using Parts = std::vector<Part>;

// Every replicated entity's parts at one Tick.
using LatestState = std::map<NetworkId, Parts>;

// The parts of one entity that differ from the Baseline.
struct EntityChange {
	NetworkId id{NetworkId::None};
	Parts parts;
};

// Fills `changes` with the parts of `current` to send to a Client that confirmed `baseline`: those that differ from
// it, and those that differed in any send made since (`since`), which the Client may be showing although they are back.
// A null `baseline` gives every part. A part `current` lacks is not a removal: that takes a part saying so. `changes`
// points into `current`.
void DiffParts(
	const Parts& current,
	const Parts* baseline,
	std::span<const Parts* const> since,
	std::vector<const Part*>& changes
);

void ApplyParts(Parts& parts, const Parts& changes);

// Appends one entity's changes as they go on the wire: [id][count] then per part [type << 1 | removed][length, unless fixed][blob]. The
// numbers are variable-length.
void AppendEntity(
	const flecs::world& world,
	std::vector<std::byte>& out,
	std::span<const PartType> types,
	MessageEncoding encoding,
	NetworkId id,
	std::span<const Part* const> parts
);

// Reads one from the front of `bytes`, which may be any bytes at all.
std::optional<EntityChange> TakeEntity(
	const flecs::world& world,
	std::span<const std::byte>& bytes,
	std::span<const PartType> types,
	MessageEncoding encoding
);

// A string with its length in front.
void AppendString(std::vector<std::byte>& out, std::string_view text);
std::optional<std::string> TakeString(std::span<const std::byte>& bytes);

} // namespace engine::networking
