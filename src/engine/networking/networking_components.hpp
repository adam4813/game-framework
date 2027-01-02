#pragma once

#include <cstdint>

namespace engine::networking {

// What a world is to a networked game.
enum class NetworkRole : int {
	Server,       // owns the simulation, whether or not anyone can join it
	RemoteClient, // shows the state of another world's Server
};

// Singleton: the state of this world's networking. Games read it and never write it.
struct NetworkStatus {
	NetworkRole role{NetworkRole::Server};
	// A Remote Client that lost its Server: the last state stays, and neither ecs::ServerOnly nor
	// ecs::RemoteClientOnly systems run. Never set on a Server.
	bool frozen{false};
};

// Singleton: what this world does when it is a Server. A game's setup changes it.
struct NetworkSettings {
	// Whether a Local Client is created at the start of the first Frame. A Dedicated Server turns it off before then.
	bool localClient{true};
};

// Tag on each Client entity in the Server's world. It lives for the Client's whole Session.
struct Client {};

// Tag on the one Client that plays in the Server's own world, with no Transport.
struct LocalClient {};

// The number a Server gives a replicated entity, naming it the same way in every Client.
enum class NetworkId : std::uint32_t { None = 0 };

} // namespace engine::networking
