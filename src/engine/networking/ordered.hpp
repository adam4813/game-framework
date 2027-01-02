#pragma once

// Internal to the networking module: Ordered Replicated Components. A Server compares each once a Tick and sends every
// change on the reliable Lane, in the order of the Spawns, Destroys and Messages around it. A change is
// [entity's Network Id u32][PartId u32][ChangeKind u8][value].

#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>

#include "replication_state.hpp"
#include "transport.hpp"

namespace engine::networking {

struct Outgoing;
struct Peer;
struct Session;

// The system that finds each Tick's changes on a Server.
void RegisterOrdered(const flecs::world& world);

// Brings a Client that is about to be told of the replica `id` up to date, behind what is queued for it already: each
// Ordered component's whole value, and each removal. Changes found on the way are queued for the Clients that have the
// entity, so call it before this one is counted among them, and queue the entity's Spawn or Bind first.
void QueueOrderedWhole(
	const flecs::world& world,
	Session& session,
	NetworkId id,
	ServerReplication::Replica& replica,
	Peer& peer,
	ConnectionId connection
);

// As QueueOrderedWhole asks, for the changes alone: call before the entity's Spawn or Bind is queued.
void UpdateOrdered(const flecs::world& world, Session& session, NetworkId id, ServerReplication::Replica& replica);

// The frame of a change waiting for one Client as that Client is to have it, noting what it is then given: nothing for
// a component that is its owner's alone, and without the names of what is hidden from it.
std::optional<std::vector<std::byte>>
ChangeFor(const flecs::world& world, Session& session, PeerReplication& peer, const Outgoing& outgoing);

// A change saying that a component has been removed, which a Client takes for one of either delivery.
std::vector<std::byte> RemovedFrame(NetworkId id, PartId part);

// Queues behind the Messages waiting, for one Client, the whole of an Ordered component as it is now, or its removal.
// Call UpdateOrdered first.
void ResendOrdered(
	const flecs::world& world,
	Session& session,
	NetworkId id,
	ServerReplication::Replica& replica,
	PartId part,
	const Peer& peer,
	ConnectionId connection
);

// Whether an Ordered component names any entity of `ids`.
bool NamesAny(
	const flecs::world& world,
	const Session& session,
	const ServerReplication::Replica& replica,
	PartId part,
	const std::set<NetworkId>& ids
);

// A Remote Client's. Takes any bytes at all; a returned text says why the Session can't go on. The change is applied
// with the Messages, in its turn.
std::optional<std::string> ReceiveChange(const flecs::world& world, std::span<const std::byte> body);

} // namespace engine::networking
