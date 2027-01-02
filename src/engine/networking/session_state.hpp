#pragma once

// Internal to the networking module: the connections of a world and what waits to be sent on them.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <flecs.h>

#include "message_registry.hpp"
#include "pacing.hpp"
#include "replicated_components.hpp"
#include "replication_state.hpp"
#include "session.hpp"

namespace engine::networking {

// When a connection was last used, for the keep-alive and the silence limit.
struct Traffic {
	// How long nothing has arrived, counting only time in which this world was polling.
	std::chrono::microseconds silent{0};
	std::chrono::microseconds lastSent{0};
};

// A connection to a listening end of this world.
struct Peer {
	std::shared_ptr<ITransport> transport;
	flecs::entity_t client{0}; // 0 until its join request is accepted
	Traffic traffic;
	// It has loaded the Level the Server names now. Replication holds state back until then.
	bool levelReady{false};
	PeerReplication replication;
	// The reliable frames made for it and not yet handed to the Transport.
	SendQueue reliable;
};

// This world's connection to the Server it is joining or has joined.
struct ServerLink {
	std::shared_ptr<ITransport> transport;
	ConnectionId connection{};
	std::chrono::microseconds started{0};
	std::vector<std::byte> request; // the join request, sent on Connected
	bool requestSent{false};
	bool joined{false};
	Traffic traffic;
	// The reliable bytes that have arrived from the Server, which pacing there is told of.
	std::uint32_t received{0};
	std::uint32_t reported{0};
	std::chrono::microseconds reportedAt{0};
};

// A Server's Message to an entity. It is encoded only as it is sent, once the entity has its Network Id.
struct TargetedMessage {
	std::shared_ptr<const RegisteredMessage> message;
	std::shared_ptr<const void> value;
	flecs::entity_t target{0};
	NetworkId id{NetworkId::None}; // set in place of `target` by a game that names it so
};

struct Outgoing {
	std::shared_ptr<ITransport> transport;
	ConnectionId connection;
	std::vector<std::byte> frame;
	std::shared_ptr<const TargetedMessage> targeted; // set in place of `frame`
	// Set in place of `frame` for one made once for several Clients. `about` is what split.hpp drops it by.
	std::shared_ptr<const std::vector<std::byte>> shared;
	std::uint32_t about{0};
	// For a change of a component, which: what of it a Client is sent depends on who it is (ChangeFor).
	std::uint32_t part{0};
};

struct JoinCall {
	JoinTarget target;
	flecs::entity_t dataType{0};
	std::shared_ptr<const void> data;
};

struct LeaveCall {};

struct Session {
	std::vector<TransportAdapter> adapters;
	std::optional<detail::JoinDataType> joinData;
	ReplicationFilter filter;
	bool filtered{false}; // there has been a filter, so something may be hidden
	// Host, Join and Leave calls, carried out at the start of the next Frame in the order made.
	std::vector<std::variant<HostOptions, JoinCall, LeaveCall>> calls;
	// Kick calls: the Client entity and the reason.
	std::vector<std::pair<flecs::entity_t, std::string>> kicks;
	// The Level this world last announced as a Server, and how many it has announced.
	std::string level;
	std::uint32_t levelNumber{0};
	// NetworkClock at this world's last Frame.
	std::chrono::microseconds lastFrame{0};

	HostOptions host;
	std::vector<std::shared_ptr<ITransport>> listening; // empty unless hosting
	std::map<ConnectionId, Peer> peers;
	std::optional<ServerLink> server;
	MessageEncoding encoding{MessageEncoding::Binary}; // of the Session
	int sendInterval{2};                               // of the Session
	std::vector<Outgoing> outbox;
	ServerReplication authority; // what this world replicates as a Server
	ClientReplication replicas;  // what it holds of another's, as a Remote Client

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

// Puts a reliable frame in a Client's queue, as pieces when it is larger than one Message. Every reliable frame for an
// accepted Client goes this way, so that they stay in order.
void QueueReliable(
	const flecs::world& world,
	Peer& peer,
	ConnectionId connection,
	std::span<const std::byte> frame,
	std::uint32_t about = 0,
	std::uint32_t part = 0
);

// Frames `message` (an encoded Message) and queues it on a connection. One too large for the Transport is logged and
// dropped with an error naming `type`.
void QueueMessageFrame(
	const flecs::world& world,
	const std::shared_ptr<ITransport>& transport,
	ConnectionId connection,
	const std::vector<std::byte>& message,
	const std::string& type
);

// As QueueMessageFrame, for one addressed to an entity in this Server's world.
void QueueTargetedMessage(
	const flecs::world& world,
	const std::shared_ptr<ITransport>& transport,
	ConnectionId connection,
	TargetedMessage message
);

// The module's setup: the state singletons and the systems that receive and send.
void RegisterSessions(const flecs::world& world);

} // namespace engine::networking
