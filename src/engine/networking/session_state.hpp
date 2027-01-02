#pragma once

// Internal to the networking module: the connections of a world and what waits to be sent on them.

#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <variant>
#include <vector>

#include <flecs.h>

#include "session.hpp"

namespace engine::networking {

// A connection to a listening end of this world.
struct Peer {
	std::shared_ptr<ITransport> transport;
	flecs::entity_t client{0}; // 0 until its join request is accepted
};

// This world's connection to the Server it is joining or has joined.
struct ServerLink {
	std::shared_ptr<ITransport> transport;
	ConnectionId connection{};
	std::chrono::microseconds started{0};
	std::vector<std::byte> request; // the join request, sent on Connected
	bool joined{false};
};

struct Outgoing {
	std::shared_ptr<ITransport> transport;
	ConnectionId connection;
	std::vector<std::byte> frame;
};

struct JoinCall {
	JoinTarget target;
	flecs::entity_t dataType{0};
	std::shared_ptr<const void> data;
};

struct Session {
	std::vector<TransportAdapter> adapters;
	std::optional<detail::JoinDataType> joinData;
	// Host and Join calls, carried out at the start of the next Frame in the order made.
	std::vector<std::variant<HostOptions, JoinCall>> calls;

	HostOptions host;
	std::vector<std::shared_ptr<ITransport>> listening; // empty unless hosting
	std::map<ConnectionId, Peer> peers;
	std::optional<ServerLink> server;
	MessageEncoding encoding{MessageEncoding::Binary}; // of the Session
	int sendInterval{2};                               // of the Session
	std::vector<Outgoing> outbox;

	// The game's fixed-step settings, held while a Session overrides them.
	struct GameFixedStep {
		bool runWhilePaused;
		int tickRate;
	};
	std::optional<GameFixedStep> gameFixedStep;
};

// Singleton. The pointer lets a send from a system, which sees the world read-only, queue on it.
struct SessionState {
	std::shared_ptr<Session> session;
};

// Frames `message` (an encoded Message) and queues it on a connection. One too large for the Transport is logged and
// dropped.
void QueueMessageFrame(
	const flecs::world& world,
	const std::shared_ptr<ITransport>& transport,
	ConnectionId connection,
	const std::vector<std::byte>& message
);

// The module's setup: the state singletons and the systems that receive and send.
void RegisterSessions(const flecs::world& world);

} // namespace engine::networking
