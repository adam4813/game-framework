#pragma once

// Internal to the networking module: Replicated Components as parts of Latest state. The parts after movement's two are
// the marked types, sorted by name, so every build of the same declarations gives a type the same PartId.

#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>

#include "fingerprint.hpp"
#include "latest_state.hpp"
#include "replicated_components.hpp"
#include "replication_state.hpp"
#include "value_codec.hpp"

namespace engine::networking {

inline constexpr PartId kFirstComponentPart = 2;

struct MarkedType {
	std::string name; // the type's full Flecs path
	detail::ReplicatedType type;
	Delivery delivery{Delivery::Latest};
	bool tag{false};
	bool entities{false}; // a field of it names an entity
	bool ownerOnly{false};
};

// ── entity fields ────────────────────────────────────────────────────────────

// A value's bytes hold Network Ids. This leaves them as they are, for reading a value only to encode it again.
const EntityCodec& WireIds();

// A Server's values to its bytes. `seen` is given each entity named, with the id that went.
EntityCodec ServerCodec(
	const flecs::world& world,
	const ServerReplication& server,
	std::vector<std::pair<flecs::entity_t, std::uint32_t>>* seen = nullptr
);

// Sets the component of type `part` on `entity`, through `stage`, from `bytes`, and remembers what it names, to fill
// those the Client hasn't yet as they arrive.
void SetLinked(
	const flecs::world& world,
	const flecs::world& stage,
	ClientReplication& client,
	NetworkId owner,
	flecs::entity_t entity,
	PartId part,
	std::span<const std::byte> bytes
);

// Forgets what one component, or every component of one entity, names.
void Unlink(ClientReplication& client, NetworkId owner, PartId part);
void Unlink(ClientReplication& client, NetworkId owner);

// `target` has arrived or gone: sets again every component that names it.
void Relink(const flecs::world& world, const flecs::world& stage, ClientReplication& client, NetworkId target);

// ── what one Client is sent ──────────────────────────────────────────────────

// Whether any marked type is owner-only, without sealing the registry.
bool AnyOwnerOnlyType(const flecs::world& world);

// A component's bytes with every field naming an entity of `hidden` left empty, or nothing where none does.
std::optional<std::vector<std::byte>> MaskHidden(
	const flecs::world& world,
	const MarkedType& marked,
	std::span<const std::byte> bytes,
	const std::set<NetworkId>& hidden
);

// One entity's parts as `peer` is to have them, or nothing where they are the ones every Client gets: without what is
// its owner's alone, which is noted as removed where `peer` was given it, and without the names of what is hidden.
// Notes in `peer.given` what it gives.
std::optional<Parts>
PartsFor(const flecs::world& world, PeerReplication& peer, NetworkId id, flecs::entity_t entity, const Parts& parts);

// The type at `part`, and the Ordered types' parts. Both seal the registry.
const MarkedType& MarkedAt(const flecs::world& world, PartId part);
const std::vector<PartId>& OrderedParts(const flecs::world& world);

// Whether an Ordered type has been registered, without sealing the registry.
bool AnyOrderedType(const flecs::world& world);

// A value in the binary encoding, which is empty for a tag. Nothing for a value that can't be sent.
std::optional<std::vector<std::byte>> EncodeMarked(
	const flecs::world& world,
	const MarkedType& marked,
	const void* value,
	const EntityCodec& entities = WireIds()
);

// A fresh value holding `bytes`, or null when they don't decode.
std::shared_ptr<void> DecodeMarked(
	const flecs::world& world,
	const MarkedType& marked,
	std::span<const std::byte> bytes,
	const EntityCodec& entities = WireIds()
);

void WarnUnencodable(const flecs::world& world, const MarkedType& marked, flecs::entity entity);

// The module's setup: the registry singleton.
void RegisterComponentParts(const flecs::world& world);

// Every kind of part, by PartId: movement's, then the marked types. Seals the registry.
const std::vector<PartType>& PartTypes(const flecs::world& world);

// Adds every marked type, sorted, with its fields. Seals the registry.
void HashReplicatedTypes(const flecs::world& world, Fingerprint& fingerprint);

// Adds to `had` each marked type that `entity` owns, so that a later removal is sent. Neither this nor NoteGivenBy
// seals the registry.
void NoteOwned(const flecs::world& world, flecs::entity entity, std::set<flecs::entity_t>& had);

// As NoteOwned, for what an instance of `prefab` is given a copy of.
void NoteGivenBy(const flecs::world& world, flecs::entity prefab, std::set<flecs::entity_t>& had);

// Appends the Latest components `entity` owns, and a removed part for each in `had` that it no longer does. What it
// inherits from its prefab isn't its own. Adds what it owns to `had`.
void CaptureComponents(
	const flecs::world& world,
	const ServerReplication& server,
	flecs::entity entity,
	std::set<flecs::entity_t>& had,
	Parts& parts
);

// Sets, adds and removes on `entity`, through `stage`, what `changed` says, where that differs from what it has.
void WriteComponents(
	const flecs::world& world,
	const flecs::world& stage,
	ClientReplication& client,
	NetworkId owner,
	flecs::entity_t entity,
	const Parts& changed
);

} // namespace engine::networking
