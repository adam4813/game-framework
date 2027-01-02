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

// Why a Join or Host failed, or a Session ended. A text goes with each.
enum class NetworkFailure : int {
	None,
	Refused,             // the Server turned the joiner away; the text is its reason
	ServerNotResponding, // no answer from the Server
	NoRoute,             // no way to the Server, the address can't be used, or the Server couldn't be opened
	BadMessage,          // one side sent something that doesn't decode
	Left,                // the Client left, by Leave or by stopping its program
	Kicked,              // the Server removed this Client
	ServerClosed,        // the Server stopped hosting, or its program stopped
	Silent,              // the connection was lost, or nothing arrived for NetworkSettings::silenceSeconds
	CodeNotFound,        // no Server has that Join Code
	ServiceUnreachable,  // the signaling service couldn't be reached, or wouldn't serve this game
	OutdatedGame,        // the signaling service speaks another version than this build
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
	// The last failure or ending, until the next Join or Host. On a Server, how a Client's Session ended is on the
	// Client entity instead (SessionEnd).
	NetworkFailure failure{NetworkFailure::None};
	std::string failureText;
	// The signaling service's own error code behind `failure`, such as "rate_limited". Empty when there is none.
	std::string failureCode;
	// The Level the Server announced (AnnounceLevel), and the announcement's number, which grows with each one. On a
	// Remote Client, load the Level when the number changes, and report that number once it is loaded.
	std::string level;
	std::uint32_t levelNumber{0};
	// On a joined Remote Client, how long nothing has arrived from the Server. Written every Frame without an OnSet.
	float serverSilenceSeconds{0.0F};
};

// Singleton: what this world does when it is a Server. A game's setup changes it.
struct NetworkSettings {
	// Whether a Local Client is created at the start of the first Frame. A Dedicated Server turns it off before then.
	bool localClient{true};
	// The game's own version text. A joiner whose text differs is refused: set it to cover what the engine can't see,
	// such as an edited Level or script.
	std::string version;
	// Ticks between the Server's state updates.
	int sendInterval{2};
	// Either side ends a Session after this long without anything from the other. Transport adapters are given it too.
	float silenceSeconds{10.0F};

	// The rest is how a Remote Client shows others (README "Interpolation"). It reads its own world's settings.

	// The least a Playback Clock trails the Server. It trails further on a link with more jitter, and never by less
	// than two send intervals.
	float interpolationDelaySeconds{0.1F};
	// How long an entity is carried on past its newest state before it is held.
	float extrapolationSeconds{0.25F};
	// How long the move back from a wrong Extrapolation takes.
	float correctionSeconds{0.1F};
	// A Playback Clock further than this from where it should be jumps there, as after a Level load.
	float clockSnapSeconds{0.5F};
	// A move between two states faster than this, in units a second, is shown as a Teleport. 0 turns that off, leaving
	// only MarkTeleport.
	float teleportSpeed{60.0F};
};

// Singleton of a joined Remote Client: its Playback Clock. Networking writes it every Frame without an OnSet; games read
// it.
struct PlaybackClock {
	// The Server Tick, with its fraction, that the last Frame showed.
	double tick{0.0};
	// How far it trails the newest state.
	float delaySeconds{0.0F};
};

// Tag on a replicated entity in a Remote Client's world, or on its prefab: its movement is written as it arrives rather
// than interpolated. Removing it blends the entity back.
struct NoInterpolation {};

// How Messages are written on the wire.
enum class MessageEncoding : int {
	Binary, // little-endian and fixed width, independent of struct layout
	Json,   // for reading by people: field names, and enums by name
};

// Tag on each Client entity in the Server's world. It lives for the Client's whole Session.
struct Client {};

// Tag on the one Client that plays in the Server's own world, with no Transport.
struct LocalClient {};

// On a Remote Client's entity in the Server's world once one of its Messages has been dropped for naming a target it
// may not: one that is hidden from it, was never sent to it or has gone. It isn't told, and its Session goes on.
struct DroppedTargets {
	std::uint32_t count{0};
};

// On a Client entity in the Server's world while its Session ends, set before the Client tag is removed: why, so an
// observer of that removal can tell.
struct SessionEnd {
	NetworkFailure kind{NetworkFailure::None};
	std::string text;
};

// Relationship from a Client entity to the replicated entity it controls. The game sets it with
// client.add<Controls>(entity), which replaces the one before, and clears it with
// client.remove<Controls>(flecs::Wildcard).
struct Controls {};

// The number a Server gives a replicated entity, naming it the same way in every Client.
enum class NetworkId : std::uint32_t { None = 0 };

// Tag that opts an entity in to replication: it exists on every Client too, moves there and goes when it goes here. It
// may sit on the entity or on its prefab. The entity must be one of: an instance of a named prefab, by IsA, which every
// build defines and each Client instantiates; part of the Level (ecs::LevelEntity), or a child such a prefab brings,
// both of which each Client already has and finds by its name path.
struct Replicated {};

// Tag on a replicated entity, or on its prefab, whose movement isn't sent: the Client's instance stays as its prefab
// and the game leave it.
struct NoMovementReplication {};

// On a replicated entity, in a hosting Server's world and in every Client's: its Network Id. Networking sets it; games read
// it.
struct NetworkIdentity {
	NetworkId id{NetworkId::None};
};

} // namespace engine::networking
