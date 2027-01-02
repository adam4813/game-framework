#include "component_parts.hpp"

#include <algorithm>
#include <format>
#include <memory>
#include <optional>
#include <utility>

#include "engine/ecs/ecs.hpp"
#include "movement.hpp"
#include "replication.hpp"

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
		auto json = EncodeJson(world, marked->type.type, value.get(), &WireIds());
		return json ? std::move(*json) : nlohmann::json{};
	};
	part.fromJson =
		[marked](const flecs::world& world, const nlohmann::json& json) -> std::optional<std::vector<std::byte>> {
		const std::shared_ptr<void> value = marked->type.create();
		if (marked->tag) {
			return json.is_object() && json.empty() ? std::optional{std::vector<std::byte>{}} : std::nullopt;
		}
		if (!DecodeJson(world, marked->type.type, value.get(), json, &WireIds())) {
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

bool AnyOwnerOnlyType(const flecs::world& world) {
	return std::ranges::any_of(world.get<ReplicatedTypes>().types, [](const auto& marked) {
		return marked->ownerOnly;
	});
}

std::optional<std::vector<std::byte>> MaskHidden(
	const flecs::world& world,
	const MarkedType& marked,
	const std::span<const std::byte> bytes,
	const std::set<NetworkId>& hidden
) {
	bool masked = false;
	const EntityCodec codec{
		.entity = [&hidden, &masked](const std::uint32_t id) -> flecs::entity_t {
			const bool hide = hidden.contains(static_cast<NetworkId>(id));
			masked = masked || hide;
			return hide ? 0 : id;
		},
	};
	const std::shared_ptr<void> value = DecodeMarked(world, marked, bytes, codec);
	if (!value || !masked) {
		return std::nullopt;
	}
	return EncodeMarked(world, marked, value.get());
}

std::optional<Parts> PartsFor(
	const flecs::world& world,
	PeerReplication& peer,
	const NetworkId id,
	const flecs::entity_t entity,
	const Parts& parts
) {
	// Movement alone is the same for all: a parent hidden from a Client takes what is under it too.
	if ((!AnyOwnerOnlyType(world) && peer.hidden.empty())
		|| std::ranges::none_of(parts, [](const Part& part) { return part.type >= kFirstComponentPart; })) {
		return std::nullopt;
	}
	const ReplicatedTypes& registry = Sealed(world);
	// Most are the same for all: nothing of it was given as its owner's, and no type it has can read otherwise here.
	const auto held = peer.given.lower_bound({entity, 0});
	if ((held == peer.given.end() || held->first != entity) && std::ranges::none_of(parts, [&](const Part& part) {
			if (part.type < kFirstComponentPart) {
				return false;
			}
			const MarkedType& marked = *registry.types[part.type - kFirstComponentPart];
			return marked.ownerOnly || (marked.entities && !peer.hidden.empty());
		})) {
		return std::nullopt;
	}
	const bool owner = peer.owned.contains(id);
	Parts own;
	bool differs = false;
	for (const Part& part : parts) {
		if (part.type < kFirstComponentPart) {
			own.push_back(part);
			continue;
		}
		const MarkedType& marked = *registry.types[part.type - kFirstComponentPart];
		if (marked.ownerOnly && !owner) {
			differs = true;
			continue;
		}
		if (marked.ownerOnly && !part.removed) {
			peer.given.insert({entity, part.type});
		}
		if (marked.entities && !part.removed && !peer.hidden.empty()) {
			if (auto masked = MaskHidden(world, marked, part.bytes, peer.hidden)) {
				own.push_back({.type = part.type, .bytes = std::move(*masked)});
				differs = true;
				continue;
			}
		}
		own.push_back(part);
	}
	// An Ordered one is taken back by a change of its own.
	if (!owner) {
		for (auto at = peer.given.lower_bound({entity, 0}); at != peer.given.end() && at->first == entity; ++at) {
			if (registry.types[at->second - kFirstComponentPart]->delivery == Delivery::Latest) {
				ApplyParts(own, {{.type = at->second, .removed = true}});
				differs = true;
			}
		}
	}
	return differs ? std::optional{std::move(own)} : std::nullopt;
}

const EntityCodec& WireIds() {
	static const EntityCodec codec{
		.id = [](const flecs::entity_t entity) { return static_cast<std::uint32_t>(entity); },
		.entity = [](const std::uint32_t id) { return static_cast<flecs::entity_t>(id); },
	};
	return codec;
}

EntityCodec ServerCodec(
	const flecs::world& world,
	const ServerReplication& server,
	std::vector<std::pair<flecs::entity_t, std::uint32_t>>* seen
) {
	return {.id = [&server, seen, raw = world.c_ptr()](const flecs::entity_t entity) {
		const auto id = static_cast<std::uint32_t>(ServerIdOf(flecs::world{raw}, server, entity));
		if (seen != nullptr) {
			seen->emplace_back(entity, id);
		}
		return id;
	}};
}

void Unlink(ClientReplication& client, const NetworkId owner, const PartId part) {
	const auto found = client.links.find({owner, part});
	if (found == client.links.end()) {
		return;
	}
	for (const NetworkId target : found->second.names) {
		const auto named = client.namedBy.find(target);
		named->second.erase({owner, part});
		if (named->second.empty()) {
			client.namedBy.erase(named);
		}
	}
	client.links.erase(found);
}

void Unlink(ClientReplication& client, const NetworkId owner) {
	for (auto at = client.links.lower_bound({owner, 0}); at != client.links.end() && at->first.first == owner;) {
		const PartId part = (at++)->first.second;
		Unlink(client, owner, part);
	}
}

void SetLinked(
	const flecs::world& world,
	const flecs::world& stage,
	ClientReplication& client,
	const NetworkId owner,
	const flecs::entity_t entity,
	const PartId part,
	const std::span<const std::byte> bytes
) {
	const MarkedType& marked = MarkedAt(world, part);
	std::set<NetworkId> names;
	const EntityCodec codec{
		.entity = [&world, &client, &names](const std::uint32_t id) -> flecs::entity_t {
			names.insert(static_cast<NetworkId>(id));
			const auto found = client.entities.find(static_cast<NetworkId>(id));
			return found != client.entities.end() && world.is_alive(found->second) ? found->second : 0;
		},
	};
	const std::shared_ptr<void> value = DecodeMarked(world, marked, bytes, codec);
	if (!value) {
		return;
	}
	// `bytes` may be the remembered ones, which Unlink is about to drop.
	std::vector<std::byte> kept{bytes.begin(), bytes.end()};
	Unlink(client, owner, part);
	if (!names.empty()) {
		for (const NetworkId target : names) {
			client.namedBy[target].insert({owner, part});
		}
		client.links[{owner, part}] = {.bytes = std::move(kept), .names = std::move(names)};
	}
	// Even where the field reads the same: an entity released here has no id, and is still not "none".
	marked.type.set(stage.entity(entity), value.get());
}

void Relink(const flecs::world& world, const flecs::world& stage, ClientReplication& client, const NetworkId target) {
	const auto named = client.namedBy.find(target);
	if (named == client.namedBy.end()) {
		return;
	}
	const std::vector<std::pair<NetworkId, PartId>> links{named->second.begin(), named->second.end()};
	for (const auto& [owner, part] : links) {
		const auto found = client.entities.find(owner);
		const auto link = client.links.find({owner, part});
		// Not one the game here has taken off since.
		if (found != client.entities.end()
			&& link != client.links.end()
			&& world.is_alive(found->second)
			&& world.entity(found->second).owns(MarkedAt(world, part).type.type)) {
			SetLinked(world, stage, client, owner, found->second, part, link->second.bytes);
		}
	}
}

std::optional<std::vector<std::byte>>
EncodeMarked(const flecs::world& world, const MarkedType& marked, const void* value, const EntityCodec& entities) {
	std::vector<std::byte> bytes;
	if (!marked.tag && !EncodeBinary(world, marked.type.type, value, bytes, &entities)) {
		return std::nullopt;
	}
	return bytes;
}

std::shared_ptr<void> DecodeMarked(
	const flecs::world& world,
	const MarkedType& marked,
	const std::span<const std::byte> bytes,
	const EntityCodec& entities
) {
	std::shared_ptr<void> value = marked.type.create();
	if (marked.tag) {
		return bytes.empty() ? value : nullptr;
	}
	return DecodeBinary(world, marked.type.type, value.get(), bytes, &entities) ? value : nullptr;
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
		if (marked->ownerOnly) {
			fingerprint.Add("owner only");
		}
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
	const ServerReplication& server,
	const flecs::entity entity,
	std::set<flecs::entity_t>& had,
	Parts& parts
) {
	const ReplicatedTypes& registry = Sealed(world);
	const EntityCodec codec = ServerCodec(world, server);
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
		auto bytes =
			EncodeMarked(world, marked, marked.tag ? nullptr : ecs_get_id(world, entity, marked.type.type), codec);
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
	ClientReplication& client,
	const NetworkId owner,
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
			Unlink(client, owner, part.type);
			continue;
		}
		if (marked.entities) {
			SetLinked(world, stage, client, owner, entity, part.type, part.bytes);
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
	bool entities = false;
	if (const auto encodable = CheckEncodable(world, type.type, &entities); !encodable) {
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
		std::make_shared<const MarkedType>(MarkedType{
			.name = name,
			.type = std::move(type),
			.delivery = options.delivery,
			.tag = info == nullptr,
			.entities = entities,
			.ownerOnly = options.ownerOnly,
		})
	);
	return {};
}

} // namespace detail

} // namespace engine::networking
