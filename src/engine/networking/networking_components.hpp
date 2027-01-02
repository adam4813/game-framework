#pragma once

#include <cstdint>
#include <string>

namespace engine::networking {

// What a world is to a networked game.
enum class NetworkRole : int {
	Server,       // owns the simulation, whether or not anyone can join it
	RemoteClient, // shows the state of another world's Server
};

// How far a Join has got.
enum class JoinProgress : int {
	None,       // not joining: a Server, or a Remote Client whose Session is over
	Connecting, // reaching the Server
	Joining,    // connected, waiting for the Server's answer
	Joined,
};

// Why a Join or Host failed, or a Session ended.
enum class NetworkFailure : int {
	None,
	Refused,             // the Server turned the joiner away; the text is its reason
	ServerNotResponding, // no answer from the Server
	NoRoute,             // the address can't be used, or the Server couldn't be opened
	BadMessage,          // the Server sent something that doesn't decode
};

// Singleton: the state of this world's networking. Games read it and never write it.
struct NetworkStatus {
	NetworkRole role{NetworkRole::Server};
	// A Remote Client that lost its Server: the last state stays, and neither ecs::ServerOnly nor
	// ecs::RemoteClientOnly systems run. Never set on a Server.
	bool frozen{false};
	// A Server open for others to join.
	bool hosting{false};
	JoinProgress progress{JoinProgress::None};
	// The last failure, until the next Join or Host.
	NetworkFailure failure{NetworkFailure::None};
	std::string failureText;
	// On a Remote Client, the Level the Server named.
	std::string level;
};

// Singleton: what this world does when it is a Server. A game's setup changes it.
struct NetworkSettings {
	// Whether a Local Client is created at the start of the first Frame. A Dedicated Server turns it off before then.
	bool localClient{true};
	// The Level joiners are told to load.
	std::string level;
	// The game's own version text. A joiner whose text differs is refused: set it to cover what the engine can't see,
	// such as an edited Level or script.
	std::string version;
	// Ticks between the Server's state updates.
	int sendInterval{2};
};

// How Messages are written on the wire.
enum class MessageEncoding : int {
	Binary, // little-endian and fixed width, independent of struct layout
	Json,   // for reading by people: field names, and enums by name
};

// Tag on each Client entity in the Server's world. It lives for the Client's whole Session.
struct Client {};

// Tag on the one Client that plays in the Server's own world, with no Transport.
struct LocalClient {};

// Relationship from a Client entity to the replicated entity it controls. The game sets it with
// client.add<Controls>(entity), which replaces the one before, and clears it with
// client.remove<Controls>(flecs::Wildcard).
struct Controls {};

// The number a Server gives a replicated entity, naming it the same way in every Client.
enum class NetworkId : std::uint32_t { None = 0 };

} // namespace engine::networking
