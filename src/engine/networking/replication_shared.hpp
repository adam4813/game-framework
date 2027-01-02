#pragma once

// Internal to the networking module: what the two halves of replication both use, a Server's in replication.cpp and a
// Remote Client's in replica_client.cpp.

#include <cstddef>
#include <string>
#include <vector>

#include <flecs.h>

#include "handshake.hpp"
#include "session_state.hpp"

namespace engine::networking {

inline Session& SessionOf(const flecs::world& world) { return *world.get<SessionState>().session; }

// The start of a frame of `kind`.
inline std::vector<std::byte> Frame(const FrameKind kind) { return {static_cast<std::byte>(kind)}; }

// The child at `path` in a prefab that `instance` is from, or null.
flecs::entity BroughtBy(flecs::entity instance, const std::string& path);

// How many are above `entity`.
int Depth(flecs::entity entity);

// The Remote Client's system that writes received state to its entities.
void RegisterReplicaClient(const flecs::world& world);

// A Remote Client's part of ForgetReplicas: destroys what the Server spawned here, and forgets what it was told.
void ForgetReceived(const flecs::world& world);

} // namespace engine::networking
