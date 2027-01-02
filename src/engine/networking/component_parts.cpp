#include "component_parts.hpp"

#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <utility>

#include "engine/ecs/ecs.hpp"
#include "movement.hpp"
#include "value_codec.hpp"

namespace engine::networking {

namespace {

// Singleton.
struct ReplicatedTypes {
	// In registration order until the first use, then sorted by name.
	std::vector<std::shared_ptr<const MarkedType>> types;
	std::vector<PartType> parts; // empty until sealed
	std::vector<PartId> ordered; // filled as it is sealed
};

PartType PartTypeOf(const std::shared_ptr<const MarkedType>& marked) {
	PartType part{.name = marked->name};
	part.valid = [marked](const flecs::world& world, const std::span<const std::byte> bytes) {
		return DecodeMarked(world, *marked, bytes) != nullptr;
	};
	part.toJson = [marked](const flecs::world& world, const std::span<const std::byte> bytes) -> nlohmann::json {
		const std::shared_ptr<void> value = DecodeMarked(world, *marked, bytes);
		if (marked->tag || !value) {
			return nlohmann::json::object();
		}
		auto json = EncodeJson(world, marked->type.type, value.get());
		return json ? std::move(*json) : nlohmann::json{};
	};
	part.fromJson =
		[marked](const flecs::world& world, const nlohmann::json& json) -> std::optional<std::vector<std::byte>> {
		const std::shared_ptr<void> value = marked->type.create();
		if (marked->tag) {
			return json.is_object() && json.empty() ? std::optional{std::vector<std::byte>{}} : std::nullopt;
		}
		if (!DecodeJson(world, marked->type.type, value.get(), json)) {
			return std::nullopt;
		}
		return EncodeMarked(world, *marked, value.get());
	};
	return part;
}

const ReplicatedTypes& Sealed(const flecs::world& world) {
	auto& registry = world.get_mut<ReplicatedTypes>();
	if (registry.parts.empty()) {
		std::ranges::sort(registry.types, {}, [](const auto& marked) { return marked->name; });
		for (PartType& movement : MovementPartTypes()) {
			registry.parts.push_back(std::move(movement));
		}
		for (const auto& marked : registry.types) {
			if (marked->delivery == Delivery::Ordered) {
				registry.ordered.push_back(static_cast<PartId>(registry.parts.size()));
			}
			registry.parts.push_back(PartTypeOf(marked));
		}
	}
	return registry;
}

PartId IdAt(const std::size_t index) { return kFirstComponentPart + static_cast<PartId>(index); }

} // namespace

void RegisterComponentParts(const flecs::world& world) {
	world.component<ReplicatedTypes>();
	world.set<ReplicatedTypes>({});
}

const std::vector<PartType>& PartTypes(const flecs::world& world) { return Sealed(world).parts; }

const MarkedType& MarkedAt(const flecs::world& world, const PartId part) {
	return *Sealed(world).types[part - kFirstComponentPart];
}

const std::vector<PartId>& OrderedParts(const flecs::world& world) { return Sealed(world).ordered; }

bool AnyOrderedType(const flecs::world& world) {
	return std::ranges::any_of(world.get<ReplicatedTypes>().types, [](const auto& marked) {
		return marked->delivery == Delivery::Ordered;
	});
}

std::optional<std::vector<std::byte>>
EncodeMarked(const flecs::world& world, const MarkedType& marked, const void* value) {
	std::vector<std::byte> bytes;
	if (!marked.tag && !EncodeBinary(world, marked.type.type, value, bytes)) {
		return std::nullopt;
	}
	return bytes;
}

std::shared_ptr<void>
DecodeMarked(const flecs::world& world, const MarkedType& marked, const std::span<const std::byte> bytes) {
	std::shared_ptr<void> value = marked.type.create();
	if (marked.tag) {
		return bytes.empty() ? value : nullptr;
	}
	return DecodeBinary(world, marked.type.type, value.get(), bytes) ? value : nullptr;
}

void WarnUnencodable(const flecs::world& world, const MarkedType& marked, const flecs::entity entity) {
	ecs::Log(world).warn(
		"[Replication] {} on '{}' can't be encoded (an enum value with no constant, or a NUL in text)",
		marked.name,
		entity.path().c_str()
	);
}

void HashReplicatedTypes(const flecs::world& world, Fingerprint& fingerprint) {
	const ReplicatedTypes& registry = Sealed(world);
	fingerprint.Add(static_cast<std::uint64_t>(registry.types.size()));
	for (const auto& marked : registry.types) {
		fingerprint.Add(marked->name);
		fingerprint.Add(static_cast<std::uint64_t>(marked->delivery));
		if (marked->type.write) {
			fingerprint.Add("delta functions");
		}
		HashType(world, marked->type.type, fingerprint);
	}
}

void NoteOwned(const flecs::world& world, const flecs::entity entity, std::set<flecs::entity_t>& had) {
	for (const auto& marked : world.get<ReplicatedTypes>().types) {
		if (entity.owns(marked->type.type)) {
			had.insert(marked->type.type);
		}
	}
}

void NoteGivenBy(const flecs::world& world, const flecs::entity prefab, std::set<flecs::entity_t>& had) {
	for (const auto& marked : world.get<ReplicatedTypes>().types) {
		const flecs::entity type = world.entity(marked->type.type);
		if (prefab.has(type.id())
			&& !type.has(flecs::OnInstantiate, flecs::Inherit)
			&& !type.has(flecs::OnInstantiate, flecs::DontInherit)) {
			had.insert(marked->type.type);
		}
	}
}

void CaptureComponents(
	const flecs::world& world,
	const flecs::entity entity,
	std::set<flecs::entity_t>& had,
	Parts& parts
) {
	const ReplicatedTypes& registry = Sealed(world);
	for (std::size_t i = 0; i < registry.types.size(); ++i) {
		const MarkedType& marked = *registry.types[i];
		const PartId id = IdAt(i);
		if (marked.delivery != Delivery::Latest) {
			continue;
		}
		if (!entity.owns(marked.type.type)) {
			if (had.contains(marked.type.type)) {
				parts.push_back({.type = id, .removed = true});
			}
			continue;
		}
		had.insert(marked.type.type);
		auto bytes = EncodeMarked(world, marked, marked.tag ? nullptr : ecs_get_id(world, entity, marked.type.type));
		// Left out, so a Client keeps the value it has.
		if (!bytes) {
			WarnUnencodable(world, marked, entity);
			continue;
		}
		parts.push_back({.type = id, .bytes = std::move(*bytes)});
	}
}

void WriteComponents(
	const flecs::world& world,
	const flecs::world& stage,
	const flecs::entity_t entity,
	const Parts& changed
) {
	const ReplicatedTypes& registry = Sealed(world);
	const flecs::entity current = world.entity(entity);
	for (const Part& part : changed) {
		if (part.type < kFirstComponentPart) {
			continue;
		}
		const MarkedType& marked = *registry.types[part.type - kFirstComponentPart];
		const flecs::id_t type = marked.type.type;
		if (part.removed) {
			// An inherited one is the prefab's, and shows through once the entity's own is gone.
			if (current.owns(type)) {
				stage.entity(entity).remove(type);
			}
			continue;
		}
		if (current.has(type)
			&& (marked.tag || EncodeMarked(world, marked, ecs_get_id(world, entity, type)) == part.bytes)) {
			continue;
		}
		if (const std::shared_ptr<void> value = DecodeMarked(world, marked, part.bytes)) {
			marked.type.set(stage.entity(entity), value.get());
		}
	}
}

namespace detail {

std::expected<void, std::string>
AddReplicatedType(const flecs::world& world, ReplicatedType type, const ReplicationOptions& options) {
	const auto fail = [&world](std::string error) -> std::expected<void, std::string> {
		ecs::Log(world).error("[Networking] RegisterReplicated: {}", error);
		return std::unexpected(std::move(error));
	};
	if (!ecs::IsRegistered<ReplicatedTypes>(world)) {
		return fail("the networking module isn't imported");
	}
	if (type.type == 0) {
		return fail("the type isn't a registered component");
	}
	const flecs::entity component = world.entity(type.type);
	const std::string name = component.path("::", "").c_str();
	const auto& registry = world.get<ReplicatedTypes>();
	if (!registry.parts.empty()) {
		return fail(std::format("{} was registered after replication started", name));
	}
	if (std::ranges::any_of(registry.types, [&type](const auto& marked) { return marked->type.type == type.type; })) {
		return fail(std::format("{} is already registered", name));
	}
	if (const auto encodable = CheckEncodable(world, type.type); !encodable) {
		return fail(std::format("{} can't be replicated: {}", name, encodable.error()));
	}
	if (type.deltas && !(type.write && type.apply)) {
		return fail(std::format("{} needs both delta functions", name));
	}
	if (type.deltas && options.delivery != Delivery::Ordered) {
		return fail(std::format("{} has delta functions, which only Delivery::Ordered uses", name));
	}
	const ecs_type_info_t* info = ecs_get_type_info(world, type.type);
	world.get_mut<ReplicatedTypes>().types.push_back(
		std::make_shared<const MarkedType>(
			MarkedType{.name = name, .type = std::move(type), .delivery = options.delivery, .tag = info == nullptr}
		)
	);
	return {};
}

} // namespace detail

} // namespace engine::networking
