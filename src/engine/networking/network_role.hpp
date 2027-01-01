#pragma once

// Internal to the networking module: a game reads NetworkStatus and never writes it.

#include <flecs.h>

#include "networking_components.hpp"

namespace engine::networking {

// Makes the world `role`: writes NetworkStatus and switches which role-tagged systems run. Inside a system (pass
// it.stage()) both apply at the next sync point. `frozen` is for a Remote Client only.
void SetNetworkRole(const flecs::world& world, NetworkRole role, bool frozen = false);

} // namespace engine::networking
