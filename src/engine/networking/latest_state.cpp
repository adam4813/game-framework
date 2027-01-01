#include "latest_state.hpp"

#include <algorithm>

#include "value_codec.hpp"

namespace engine::networking {

namespace {

void AppendVar(std::vector<std::byte>& out, std::uint32_t value) {
	while (value >= 0x80) {
		out.push_back(static_cast<std::byte>(value | 0x80));
		value >>= 7;
	}
	out.push_back(static_cast<std::byte>(value));
}

std::optional<std::uint32_t> TakeVar(std::span<const std::byte>& bytes) {
	std::uint32_t value = 0;
	for (int shift = 0; shift < 32 && !bytes.empty(); shift += 7) {
		const auto byte = static_cast<std::uint32_t>(bytes.front());
		bytes = bytes.subspan(1);
		value |= (byte & 0x7F) << shift;
		if ((byte & 0x80) == 0) {
			return value;
		}
	}
	return std::nullopt;
}

std::optional<std::span<const std::byte>> TakeBytes(std::span<const std::byte>& bytes, const std::size_t count) {
	if (count > bytes.size()) {
		return std::nullopt;
	}
	const auto taken = bytes.first(count);
	bytes = bytes.subspan(count);
	return taken;
}

} // namespace

void DiffParts(
	const Parts& current,
	const Parts* baseline,
	const std::span<const Parts* const> since,
	std::vector<const Part*>& changes
) {
	const auto differs = [baseline](const Part& part) {
		return baseline == nullptr || !std::ranges::contains(*baseline, part);
	};
	changes.clear();
	for (const Part& part : current) {
		const bool differed = std::ranges::any_of(since, [&](const Parts* sent) {
			const auto at = std::ranges::find(*sent, part.type, &Part::type);
			return at != sent->end() && differs(*at);
		});
		if (differed || differs(part)) {
			changes.push_back(&part);
		}
	}
}

void ApplyParts(Parts& parts, const Parts& changes) {
	for (const Part& change : changes) {
		const auto at = std::ranges::lower_bound(parts, change.type, {}, &Part::type);
		if (at != parts.end() && at->type == change.type) {
			*at = change;
		}
		else {
			parts.insert(at, change);
		}
	}
}

void AppendEntity(
	const flecs::world& world,
	std::vector<std::byte>& out,
	const std::span<const PartType> types,
	const MessageEncoding encoding,
	const NetworkId id,
	const std::span<const Part* const> parts
) {
	AppendVar(out, static_cast<std::uint32_t>(id));
	AppendVar(out, static_cast<std::uint32_t>(parts.size()));
	for (const Part* each : parts) {
		const Part& part = *each;
		AppendVar(out, (part.type << 1) | (part.removed ? 1U : 0U));
		if (part.removed) {
			continue;
		}
		if (encoding == MessageEncoding::Json) {
			const std::vector<std::byte> text = DumpJson(types[part.type].toJson(world, part.bytes));
			AppendVar(out, static_cast<std::uint32_t>(text.size()));
			out.insert(out.end(), text.begin(), text.end());
			continue;
		}
		if (types[part.type].fixedSize == 0) {
			AppendVar(out, static_cast<std::uint32_t>(part.bytes.size()));
		}
		out.insert(out.end(), part.bytes.begin(), part.bytes.end());
	}
}

std::optional<EntityChange> TakeEntity(
	const flecs::world& world,
	std::span<const std::byte>& bytes,
	const std::span<const PartType> types,
	const MessageEncoding encoding
) {
	const auto id = TakeVar(bytes);
	const auto count = TakeVar(bytes);
	if (!id || *id == 0 || !count || *count > types.size()) {
		return std::nullopt;
	}
	EntityChange entity{.id = static_cast<NetworkId>(*id)};
	for (std::uint32_t i = 0; i < *count; ++i) {
		const auto tag = TakeVar(bytes);
		if (!tag || (*tag >> 1) >= types.size()) {
			return std::nullopt;
		}
		Part part{.type = *tag >> 1, .removed = (*tag & 1) != 0};
		if (!part.removed) {
			const PartType& type = types[part.type];
			const bool json = encoding == MessageEncoding::Json;
			std::optional<std::uint32_t> length;
			if (json || type.fixedSize == 0) {
				length = TakeVar(bytes);
			}
			else {
				length = static_cast<std::uint32_t>(type.fixedSize);
			}
			const auto blob = length ? TakeBytes(bytes, *length) : std::nullopt;
			if (!blob) {
				return std::nullopt;
			}
			if (json) {
				const auto parsed = ParseJson(*blob);
				auto read = parsed ? type.fromJson(world, *parsed) : std::nullopt;
				if (!read) {
					return std::nullopt;
				}
				part.bytes = std::move(*read);
			}
			else if (type.valid && !type.valid(world, *blob)) {
				return std::nullopt;
			}
			else {
				part.bytes.assign(blob->begin(), blob->end());
			}
		}
		entity.parts.push_back(std::move(part));
	}
	return entity;
}

void AppendString(std::vector<std::byte>& out, const std::string_view text) {
	AppendVar(out, static_cast<std::uint32_t>(text.size()));
	const auto bytes = std::as_bytes(std::span{text});
	out.insert(out.end(), bytes.begin(), bytes.end());
}

std::optional<std::string> TakeString(std::span<const std::byte>& bytes) {
	const auto length = TakeVar(bytes);
	const auto taken = length ? TakeBytes(bytes, *length) : std::nullopt;
	if (!taken) {
		return std::nullopt;
	}
	return std::string(reinterpret_cast<const char*>(taken->data()), taken->size());
}

} // namespace engine::networking
