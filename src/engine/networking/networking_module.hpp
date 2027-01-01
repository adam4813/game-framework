#pragma once

#include <flecs.h>

namespace engine::networking {

// Flecs module: makes the world a private Server and holds its NetworkStatus. Experimental. Optional: import it with
// the ModuleRegistry's "networking" entry.
class NetworkingModule {
public:
	explicit NetworkingModule(const flecs::world& world);
};

} // namespace engine::networking
