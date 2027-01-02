#pragma once

// Internal to the networking module: replicated entities crossing from a Server to its Remote Clients.
//
// Before the Destroy of an entity of the Level, a Keep names by anchor and path each entity a Client has below it without a
// Network Id, which is still here and so is to be set down first.
//
// A Spawn (Network Id, prefab, first state), a Bind (the anchor's Network Id, a name path, first state: an entity the
// Client already has, from its Level or a prefab it spawned), a Destroy and a Release (the Client forgets the id and
// keeps the entity, as when the Server stops replicating one it still has) go on the reliable Lane. Latest state goes on the unreliable
// Lane every send interval, as what differs from the send the Client last confirmed:
// [tick u32][baseline tick u32, 0 for a Full Sync][message index u32][messages in this send u32][entities].
// An entity's movement says which parent it is under (movement.hpp), so a new parent travels as Latest state. The
// Destroy of the old one is reliable and could overtake it, and take the entity with it. So before a Destroy, or a Level,
// the Server sends a Detach on the reliable Lane for each survivor a Client may have under what goes: [tick u32][entity,
// its movement alone]. State from that Tick or before no longer counts for it, and later sends hold it whole until one of
// them is confirmed.
//
// A Client confirms a send, by its tick, only once it has applied all of it. A Confirm is
// [tick u32, 0 for none][reliable bytes received u32], sent as either changes and again every so often, as one lost
// would hold the Server's queue back.

#include <chrono>
#include <cstddef>
#include <optional>
#include <span>
#include <string>

#include <flecs.h>

#include "fingerprint.hpp"
#include "message_registry.hpp"
#include "networking_components.hpp"

namespace engine::networking {

struct ClientReplication;
struct Placement;

struct Peer;
struct Session;

// The components replication adds, and the system that writes received state to a Remote Client's entities.
void RegisterReplication(const flecs::world& world);

// Adds the paths, sorted, of the prefabs this build says it replicates: named ones carrying Replicated that aren't part
// of another prefab. One spawned without the tag is checked as its Spawn arrives instead.
void HashPrefabs(const flecs::world& world, Fingerprint& fingerprint);

// ── a Server ─────────────────────────────────────────────────────────────────

// Gives a Network Id to each entity that has become replicated, and with `identify` puts it on the entity. Call before
// anything that names one is sent, and while not hosting too, so that what a Level loses before a Host is known.
void RegisterReplicas(const flecs::world& world, bool identify);

// Forgets every entity of the Level, as the Server names another: a Client unloads its own.
void ForgetLevelReplicas(const flecs::world& world);

// Looks at what each Client may see and owns, now that the replicas are registered and before anything is made for
// one: takes from it what has become hidden, and what it no longer owns, and queues what its ownership and the names in
// its components have changed. What has become visible is sent by SendSpawns and SendState.
void UpdateVisibility(const flecs::world& world);

// Tells each Client whose Level is ready of the entities it hasn't been sent.
void SendSpawns(const flecs::world& world);

// Tells each Client of the entities that have gone or are no longer replicated, then forgets them.
void SendDestroys(const flecs::world& world);

// Sends Latest state, when the send interval has passed.
void SendState(const flecs::world& world);

// A Client's report: the send it confirms, 0 for none, and the reliable bytes it has received. A returned text says why
// the Session can't go on: a body that doesn't decode, or more bytes than it was sent. A confirmation of a send no
// longer remembered is ignored.
std::optional<std::string> ReceiveConfirm(Peer& peer, std::span<const std::byte> body, std::chrono::microseconds now);

// ── a Remote Client ──────────────────────────────────────────────────────────

// In replica_client.cpp.

// Each takes any bytes at all. A returned text or false says why the Session can't go on.
std::optional<std::string> ReceiveSpawn(const flecs::world& world, std::span<const std::byte> body);
std::optional<std::string> ReceiveBind(const flecs::world& world, std::span<const std::byte> body);
bool ReceiveDestroy(const flecs::world& world, std::span<const std::byte> body);
bool ReceiveRelease(const flecs::world& world, std::span<const std::byte> body);
bool ReceiveState(const flecs::world& world, std::span<const std::byte> body);
bool ReceiveDetach(const flecs::world& world, std::span<const std::byte> body);
bool ReceiveKeep(const flecs::world& world, std::span<const std::byte> body);

// Reports the newest send applied since the last call, and the reliable bytes received (pacing.hpp).
void SendConfirm(const flecs::world& world);

// Moves `entity` to the parent `placement` names. False while that parent isn't here, which leaves it at the root.
bool PlaceUnder(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	NetworkId id,
	flecs::entity_t entity,
	const Placement& placement
);

// Takes the Network Ids off the entities of the Level the Server has left, before it sends the next Level's.
void UnbindLevel(const flecs::world& world, const flecs::world& stage, std::uint32_t levelNumber);

// Destroys what the Server spawned here and clears every Network Id, as a world leaves its Server.
void ForgetReplicas(const flecs::world& world);

// ── Message targets ──────────────────────────────────────────────────────────

// The Network Id of `entity` in this world, or None.
NetworkId IdOf(const flecs::world& world, flecs::entity_t entity);

// This world's entity for the target of a waiting Message, or 0 for one that is gone, isn't replicated here or, from a
// Client, was never sent to it.
flecs::entity_t ResolveTarget(const flecs::world& world, const PendingMessage& pending);

} // namespace engine::networking
