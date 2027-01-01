#pragma once

// Internal to the networking module: replicated entities crossing from a Server to its Remote Clients.
//
// A Spawn (Network Id, prefab, first state) and a Destroy go on the reliable Lane. Latest state goes on the unreliable
// Lane every send interval, as what differs from the send the Client last confirmed:
// [tick u32][baseline tick u32, 0 for a Full Sync][message index u32][messages in this send u32][entities].
// A Client confirms a send, by its tick, only once it has applied all of it.

#include <cstddef>
#include <optional>
#include <span>
#include <string>

#include <flecs.h>

#include "fingerprint.hpp"
#include "message_registry.hpp"
#include "networking_components.hpp"

namespace engine::networking {

struct Peer;
struct Session;

// The components replication adds, and the system that writes received state to a Remote Client's entities.
void RegisterReplication(const flecs::world& world);

// Adds the paths, sorted, of the prefabs this build says it replicates: named ones carrying Replicated that aren't part
// of another prefab. One spawned without the tag is checked as its Spawn arrives instead.
void HashPrefabs(const flecs::world& world, Fingerprint& fingerprint);

// ── a Server ─────────────────────────────────────────────────────────────────

// Gives a Network Id to each entity that has become replicated. Call before anything that names one is sent.
void RegisterReplicas(const flecs::world& world);

// Tells each Client whose Level is ready of the entities it hasn't been sent.
void SendSpawns(const flecs::world& world);

// Tells each Client of the entities that have gone, then forgets them.
void SendDestroys(const flecs::world& world);

// Sends Latest state, when the send interval has passed.
void SendState(const flecs::world& world);

// False for a body that doesn't decode. A confirmation of a send no longer remembered is ignored.
bool ReceiveConfirm(Peer& peer, std::span<const std::byte> body);

// ── a Remote Client ──────────────────────────────────────────────────────────

// Each takes any bytes at all. A returned text or false says why the Session can't go on.
std::optional<std::string> ReceiveSpawn(const flecs::world& world, std::span<const std::byte> body);
bool ReceiveDestroy(const flecs::world& world, std::span<const std::byte> body);
bool ReceiveState(const flecs::world& world, std::span<const std::byte> body);

// Confirms the newest send applied since the last call.
void SendConfirm(const flecs::world& world);

// Destroys what the Server spawned here and clears every Network Id, as a world leaves its Server.
void ForgetReplicas(const flecs::world& world);

// ── Message targets ──────────────────────────────────────────────────────────

// The Network Id of `entity` in this world, or None.
NetworkId IdOf(const flecs::world& world, flecs::entity_t entity);

// This world's entity for the target of a waiting Message, or 0 for one that is gone, isn't replicated here or, from a
// Client, was never sent to it.
flecs::entity_t ResolveTarget(const flecs::world& world, const PendingMessage& pending);

} // namespace engine::networking
