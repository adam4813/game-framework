#pragma once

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

} // namespace engine::networking
