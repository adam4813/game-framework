#include "session.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include <spdlog/spdlog.h>

#include "component_parts.hpp"
#include "engine/core/stop_steps.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/fixed_step/fixed_step_components.hpp"
#include "handshake.hpp"
#include "message_registry.hpp"
#include "network_role.hpp"
#include "ordered.hpp"
#include "replication.hpp"
#include "session_state.hpp"

namespace engine::networking {

namespace {

// A connection with nothing else to send says it is alive this often.
constexpr std::chrono::seconds kKeepAlive{1};
// The most silence one Frame adds. A longer gap between two of this world's Frames, as a Level load leaves, is time
// in which it wasn't polling, which the peer isn't charged for.
constexpr std::chrono::milliseconds kMostSilencePerFrame{250};

Session& SessionOf(const flecs::world& world) { return *world.get<SessionState>().session; }

template<typename Change>
void UpdateStatus(const flecs::world& world, Change change) {
	NetworkStatus status = world.get<NetworkStatus>();
	change(status);
	world.set<NetworkStatus>(status);
}

// While others share the simulation, a pause menu must not stop the Tick.
void ShareFixedStep(const flecs::world& world, const std::optional<int> tickRate) {
	if (!ecs::HasSingleton<fixed_step::FixedStepConfig>(world)) {
		return;
	}
	auto& config = world.get_mut<fixed_step::FixedStepConfig>();
	SessionOf(world).gameFixedStep = {.runWhilePaused = config.run_while_paused, .tickRate = config.tick_rate};
	config.run_while_paused = true;
	config.tick_rate = tickRate.value_or(config.tick_rate);
}

void RestoreFixedStep(const flecs::world& world) {
	Session& session = SessionOf(world);
	if (!session.gameFixedStep) {
		return;
	}
	auto& config = world.get_mut<fixed_step::FixedStepConfig>();
	config.run_while_paused = session.gameFixedStep->runWhilePaused;
	config.tick_rate = session.gameFixedStep->tickRate;
	session.gameFixedStep.reset();
}

std::uint64_t BuildFingerprint(const flecs::world& world) {
	Fingerprint fingerprint;
	fingerprint.Add(static_cast<std::uint64_t>(kProtocolVersion));
	HashMessageTypes(world, fingerprint);
	HashPrefabs(world, fingerprint);
	HashReplicatedTypes(world, fingerprint);
	if (const auto& joinData = SessionOf(world).joinData) {
		fingerprint.Add("join data");
		HashType(world, joinData->type, fingerprint);
	}
	fingerprint.Add(world.get<NetworkSettings>().version);
	return fingerprint.Value();
}

const TransportAdapter* FindAdapter(const Session& session, const std::string_view address) {
	const auto found = std::ranges::find_if(session.adapters, [address](const TransportAdapter& adapter) {
		return adapter.takes && adapter.connect && adapter.takes(address);
	});
	return found == session.adapters.end() ? nullptr : &*found;
}

// A Message in its frame, or nothing, with an error, for one the connection can't carry.
std::optional<std::vector<std::byte>> FrameMessage(
	const flecs::world& world,
	const ITransport& transport,
	const ConnectionId connection,
	const std::vector<std::byte>& message,
	const std::string& type
) {
	std::vector<std::byte> frame;
	frame.reserve(message.size() + 1);
	frame.push_back(static_cast<std::byte>(FrameKind::Message));
	frame.insert(frame.end(), message.begin(), message.end());
	const std::size_t largest = transport.LargestMessage(connection, Lane::Reliable);
	if (frame.size() <= largest) {
		return frame;
	}
	// 0 is a connection that has just closed.
	if (largest > 0) {
		ecs::Log(world)
			.error("[Networking] Dropped {}: it is {} bytes and the Transport carries {}", type, frame.size(), largest);
	}
	return std::nullopt;
}

// Hands one frame on: to the Client's queue, or for this world's Server straight to the Transport.
void Deliver(const flecs::world& world, const Outgoing& outgoing, const std::span<const std::byte> frame) {
	const auto peer = SessionOf(world).peers.find(outgoing.connection);
	if (peer != SessionOf(world).peers.end()) {
		if (outgoing.part != 0) {
			const auto own = ChangeFor(world, SessionOf(world), peer->second.replication, outgoing);
			if (own) {
				QueueReliable(world, peer->second, outgoing.connection, *own, outgoing.about, outgoing.part);
			}
			return;
		}
		QueueReliable(world, peer->second, outgoing.connection, frame, outgoing.about);
		return;
	}
	outgoing.transport->Send(outgoing.connection, Lane::Reliable, frame);
}

SendQueue::Hand HandTo(const ConnectionId connection, const Peer& peer) {
	return [&peer, connection](const std::span<const std::byte> frame) {
		peer.transport->Send(connection, Lane::Reliable, frame);
	};
}

// With FlushEnding, the one place a Client's queued frames are handed to its Transport.
void FlushReliable(const flecs::world& world, const ConnectionId connection, Peer& peer) {
	const std::chrono::microseconds now = world.get<NetworkClock>().now();
	if (peer.reliable.Flush(now, HandTo(connection, peer))) {
		peer.traffic.lastSent = now;
	}
}

void SendOutgoing(const flecs::world& world, const Outgoing& outgoing) {
	if (!outgoing.targeted) {
		Deliver(world, outgoing, outgoing.shared ? *outgoing.shared : outgoing.frame);
		return;
	}
	const TargetedMessage& message = *outgoing.targeted;
	const Session& session = SessionOf(world);
	const std::string& name = message.message->name;
	NetworkId target = message.id;
	if (target == NetworkId::None) {
		const auto found = session.authority.ids.find(message.target);
		target = found == session.authority.ids.end() ? NetworkId::None : found->second;
	}
	// Nor is a Client told of one it hasn't been sent, which may be hidden from it.
	const auto peer = session.peers.find(outgoing.connection);
	if (target == NetworkId::None
		|| (peer != session.peers.end() && !peer->second.replication.spawned.contains(target))) {
		ecs::Log(world).debug("[Networking] Dropped {}: the Client doesn't have its target", name);
		return;
	}
	const auto bytes = EncodeMessage(world, session.encoding, message.message->type.type, target, message.value.get());
	if (!bytes) {
		ecs::Log(world).error("[Networking] Send {}: {}", name, bytes.error());
		return;
	}
	if (const auto frame = FrameMessage(world, *outgoing.transport, outgoing.connection, *bytes, name)) {
		Deliver(world, outgoing, *frame);
	}
}

// Sends what waits for `connection` now, as its Session ends, so that what is sent next arrives behind it.
void FlushOutbox(const flecs::world& world, const ConnectionId connection) {
	std::erase_if(SessionOf(world).outbox, [&world, connection](const Outgoing& outgoing) {
		if (outgoing.connection != connection) {
			return false;
		}
		SendOutgoing(world, outgoing);
		return true;
	});
	const auto peer = SessionOf(world).peers.find(connection);
	if (peer != SessionOf(world).peers.end()) {
		peer->second.reliable.FlushEnding(world.get<NetworkClock>().now(), HandTo(connection, peer->second));
	}
}

std::chrono::microseconds SilenceLimit(const flecs::world& world) {
	return std::chrono::duration_cast<std::chrono::microseconds>(
		std::chrono::duration<float>(world.get<NetworkSettings>().silenceSeconds)
	);
}

// ── the end of a Session, as a Remote Client ─────────────────────────────────

// The one way this world's link to a Server ends, a join in progress included. A joined world stays a Remote Client,
// frozen; one still joining is left as it was.
void EndServerLink(
	const flecs::world& world,
	flecs::world stage,
	const NetworkFailure kind,
	const std::string& text,
	const std::string& code = {}
) {
	Session& session = SessionOf(world);
	if (!session.server) {
		return;
	}
	const ServerLink link = std::move(*session.server);
	session.server.reset();
	// A Server that refused has already closed.
	if (link.requestSent && kind != NetworkFailure::Refused) {
		FlushOutbox(world, link.connection);
		link.transport->Send(link.connection, Lane::Reliable, EncodeGoodbye(kind, text));
	}
	link.transport->Disconnect(link.connection, text);
	session.outbox.clear();

	if (link.joined) {
		ecs::Log(world).info("[Networking] The Session ended: {}", text);
		// Merged here, as at the Welcome, so no system of either role runs on a half-ended Session.
		SetNetworkRole(stage, NetworkRole::RemoteClient, true);
		stage.merge();
		RestoreFixedStep(world);
	}
	else {
		ecs::Log(world).info("[Networking] Join failed: {}", text);
	}
	UpdateStatus(world, [&](NetworkStatus& status) {
		status.progress = JoinProgress::None;
		status.failure = kind;
		status.failureText = text;
		status.failureCode = code;
		status.serverSilenceSeconds = 0.0F;
	});
}

// Why a Join failed, from what the Transport could tell.
NetworkFailure JoinFailure(const DisconnectKind kind) {
	switch (kind) {
	case DisconnectKind::NoRoute: return NetworkFailure::NoRoute;
	case DisconnectKind::CodeNotFound: return NetworkFailure::CodeNotFound;
	case DisconnectKind::ServiceUnreachable: return NetworkFailure::ServiceUnreachable;
	case DisconnectKind::OutdatedGame: return NetworkFailure::OutdatedGame;
	case DisconnectKind::Other: break;
	}
	return NetworkFailure::ServerNotResponding;
}

// What a Remote Client holds from its Server, cleared as it leaves or as it joins again from frozen.
void ForgetServer(const flecs::world& world) {
	DropReceived(world);
	ForgetReplicas(world);
}

// ── the end of a Session, as a Server ────────────────────────────────────────

// A Client entity goes: the game's observers of the Client tag's removal run while the entity is whole, SessionEnd
// included, then the body it still controls goes with it unless that is part of the Level.
void RemoveClient(
	const flecs::world& world,
	flecs::world stage,
	const flecs::entity_t client,
	const NetworkFailure kind,
	const std::string& text
) {
	if (!world.is_alive(client)) {
		return;
	}
	stage.entity(client).set<SessionEnd>({.kind = kind, .text = text});
	stage.merge();
	stage.entity(client).remove<Client>();
	stage.merge();
	if (!world.is_alive(client)) {
		return;
	}
	const flecs::entity body = world.entity(client).target<Controls>();
	if (body && !body.has<ecs::LevelEntity>()) {
		stage.entity(body).destruct();
	}
	stage.entity(client).destruct();
	stage.merge();
}

// The one way a connection to this Server ends, a joiner not yet accepted included.
void EndClient(
	const flecs::world& world,
	const flecs::world& stage,
	const ConnectionId connection,
	const NetworkFailure kind,
	const std::string& text
) {
	Session& session = SessionOf(world);
	const auto found = session.peers.find(connection);
	if (found == session.peers.end()) {
		return;
	}
	FlushOutbox(world, connection);
	const Peer peer = found->second;
	// Forgotten first, so what the game sends as the Client is removed doesn't go to it.
	session.peers.erase(found);
	if (peer.client != 0) {
		ecs::Log(world).info("[Networking] A Client's Session ended: {}", text);
		peer.transport->Send(connection, Lane::Reliable, EncodeGoodbye(kind, text));
	}
	peer.transport->Disconnect(connection, text);
	if (peer.client != 0) {
		RemoveClient(world, stage, peer.client, kind, text);
	}
}

void Refuse(
	const flecs::world& world,
	const flecs::world& stage,
	const ConnectionId connection,
	const std::string& reason
) {
	ecs::Log(world).info("[Networking] Refused a joiner: {}", reason);
	SessionOf(world).peers.at(connection).transport->Send(connection, Lane::Reliable, EncodeRefused(reason));
	EndClient(world, stage, connection, NetworkFailure::Refused, reason);
}

void Drop(const flecs::world& world, const flecs::world& stage, const ConnectionId connection, const std::string& why) {
	ecs::Log(world).warn("[Networking] Disconnected a Client: {}", why);
	EndClient(world, stage, connection, NetworkFailure::BadMessage, why);
}

void CarryOutKicks(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	while (!session.kicks.empty()) {
		for (const auto& [client, reason] : std::exchange(session.kicks, {})) {
			const auto peer =
				std::ranges::find(session.peers, client, [](const auto& entry) { return entry.second.client; });
			if (peer != session.peers.end()) {
				EndClient(world, stage, peer->first, NetworkFailure::Kicked, reason);
			}
			else if (world.is_alive(client)) {
				ecs::Log(world).error("[Networking] Kick: that entity isn't a Remote Client");
			}
		}
	}
}

// Closes a hosting Server to others, in place.
void CloseServer(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	const std::string reason = "the Server closed";
	while (!session.peers.empty()) {
		const auto& [connection, peer] = *session.peers.begin();
		if (peer.client == 0) {
			Refuse(world, stage, connection, reason);
		}
		else {
			EndClient(world, stage, connection, NetworkFailure::ServerClosed, reason);
		}
	}
	session.listening.clear();
	session.host = {}; // the caller's listening ends too, so a port is freed
	RestoreFixedStep(world);
	UpdateStatus(world, [](NetworkStatus& status) { status.hosting = false; });
}

void CarryOutLeave(const flecs::world& world, flecs::world stage) {
	Session& session = SessionOf(world);
	EndServerLink(world, stage, NetworkFailure::Left, "left");
	if (world.get<NetworkStatus>().role == NetworkRole::RemoteClient) {
		ForgetServer(world);
		SetNetworkRole(stage, NetworkRole::Server);
		stage.merge();
		UpdateStatus(world, [](NetworkStatus& status) {
			status.level.clear();
			status.levelNumber = 0;
		});
		CreateLocalClient(stage);
		stage.merge();
	}
	if (!session.listening.empty()) {
		CloseServer(world, stage);
	}
}

// ── joining ──────────────────────────────────────────────────────────────────

void CarryOutJoin(const flecs::world& world, JoinCall call) {
	Session& session = SessionOf(world);
	if (!session.listening.empty() || session.server) {
		ecs::Log(world).error("[Networking] Join: already {}", session.server ? "joining or joined" : "hosting");
		return;
	}
	if (call.data && (!session.joinData || session.joinData->type != call.dataType)) {
		ecs::Log(world).error("[Networking] Join: that type isn't the one given to RegisterJoinData");
		return;
	}

	std::vector<std::byte> data;
	if (session.joinData) {
		const std::shared_ptr<const void> value = call.data ? call.data : session.joinData->create();
		if (const auto encoded = EncodeBinary(world, session.joinData->type, value.get(), data); !encoded) {
			ecs::Log(world).error("[Networking] Join: the join data {}", encoded.error());
			return;
		}
	}

	const auto noRoute = [&world](const std::string& text) {
		ecs::Log(world).info("[Networking] Join failed: {}", text);
		UpdateStatus(world, [&](NetworkStatus& status) {
			status.progress = JoinProgress::None;
			status.failure = NetworkFailure::NoRoute;
			status.failureText = text;
			status.failureCode.clear();
		});
	};
	UpdateStatus(world, [](NetworkStatus& status) {
		status.progress = JoinProgress::Connecting;
		status.failure = NetworkFailure::None;
		status.failureText.clear();
		status.failureCode.clear();
	});

	std::shared_ptr<ITransport> transport = std::move(call.target.transport);
	if (!transport) {
		const TransportAdapter* adapter = FindAdapter(session, call.target.address);
		if (adapter == nullptr) {
			noRoute(std::format("nothing can reach '{}'", call.target.address));
			return;
		}
		auto made = adapter->connect(call.target.address, world.get<NetworkSettings>());
		if (!made) {
			noRoute(made.error());
			return;
		}
		transport = std::move(*made);
	}
	const auto connection = transport->Connect(call.target.address);
	if (!connection) {
		noRoute(connection.error());
		return;
	}
	session.server = ServerLink{
		.transport = std::move(transport),
		.connection = *connection,
		.started = world.get<NetworkClock>().now(),
		.request = EncodeJoinRequest(BuildFingerprint(world), data),
	};
}

void BecomeRemoteClient(const flecs::world& world, flecs::world stage, const Welcome& welcome) {
	Session& session = SessionOf(world);
	session.server->joined = true;
	session.encoding = welcome.encoding;
	session.sendInterval = static_cast<int>(welcome.sendInterval);

	ForgetServer(world);
	session.level.clear(); // the Level this world had announced is not the one it is now in
	session.replicas.levelNumber = welcome.levelNumber;
	// First, so the game can save in its reaction while the world is still its own.
	RemoveLocalClient(world);
	// Through a stage the status and ecs::RunningRole change at once, but which systems are OutOfRole only at the
	// merge. This system is immediate and merges here, so no ServerOnly system runs under the new role in between.
	SetNetworkRole(stage, NetworkRole::RemoteClient);
	stage.merge();
	ShareFixedStep(world, static_cast<int>(welcome.tickRate));
	UpdateStatus(world, [&](NetworkStatus& status) {
		status.progress = JoinProgress::Joined;
		status.failure = NetworkFailure::None;
		status.failureText.clear();
		status.failureCode.clear();
		status.level = welcome.level;
		status.levelNumber = welcome.levelNumber;
	});
}

void HandleAnswer(const flecs::world& world, const flecs::world& stage, const std::span<const std::byte> payload) {
	const auto frame = DecodeHandshake(payload);
	if (frame && frame->kind == FrameKind::Refused) {
		if (const auto reason = DecodeRefused(frame->body)) {
			EndServerLink(world, stage, NetworkFailure::Refused, *reason);
			return;
		}
	}
	if (frame && frame->kind == FrameKind::Welcome && frame->version == kProtocolVersion) {
		if (const auto welcome = DecodeWelcome(frame->body)) {
			BecomeRemoteClient(world, stage, *welcome);
			return;
		}
	}
	EndServerLink(world, stage, NetworkFailure::BadMessage, "the Server's answer doesn't decode");
}

void HandleFromServer(const flecs::world& world, const flecs::world& stage, const std::span<const std::byte> payload) {
	Session& session = SessionOf(world);
	const auto kind = payload.empty() ? FrameKind{} : static_cast<FrameKind>(payload.front());
	const auto body = payload.empty() ? payload : payload.subspan(1);
	std::string bad = "the Server sent something that doesn't decode";
	if (kind == FrameKind::Message) {
		const auto error = QueueReceived(world, session.encoding, body, false, 0);
		if (!error) {
			return;
		}
		bad = *error;
	}
	else if (kind == FrameKind::KeepAlive && body.empty()) {
		return;
	}
	else if (kind == FrameKind::Piece) {
		auto whole = session.replicas.pieces.Take(body);
		if (whole) {
			// A piece of a piece is nothing any Server sends.
			if (!*whole) {
				return;
			}
			if (static_cast<FrameKind>((*whole)->front()) != FrameKind::Piece) {
				HandleFromServer(world, stage, **whole);
				return;
			}
		}
		else {
			bad = whole.error();
		}
	}
	else if (kind == FrameKind::Change) {
		const auto error = ReceiveChange(world, body);
		if (!error) {
			return;
		}
		bad = *error;
	}
	else if (kind == FrameKind::Spawn) {
		const auto error = ReceiveSpawn(world, body);
		if (!error) {
			return;
		}
		bad = *error;
	}
	else if (kind == FrameKind::Bind) {
		const auto error = ReceiveBind(world, body);
		if (!error) {
			return;
		}
		bad = *error;
	}
	else if (kind == FrameKind::Destroy) {
		if (ReceiveDestroy(world, body)) {
			return;
		}
	}
	else if (kind == FrameKind::Release) {
		if (ReceiveRelease(world, body)) {
			return;
		}
	}
	else if (kind == FrameKind::State) {
		if (ReceiveState(world, body)) {
			return;
		}
	}
	else if (kind == FrameKind::Detach) {
		if (ReceiveDetach(world, body)) {
			return;
		}
	}
	else if (kind == FrameKind::Keep) {
		if (ReceiveKeep(world, body)) {
			return;
		}
	}
	else if (kind == FrameKind::Level) {
		if (const auto level = DecodeLevel(body)) {
			UnbindLevel(world, stage, level->number);
			UpdateStatus(world, [&](NetworkStatus& status) {
				status.level = level->name;
				status.levelNumber = level->number;
			});
			return;
		}
	}
	else if (kind == FrameKind::Goodbye) {
		if (const auto goodbye = DecodeGoodbye(body)) {
			const bool servers = goodbye->kind == NetworkFailure::Kicked
								 || goodbye->kind == NetworkFailure::BadMessage
								 || goodbye->kind == NetworkFailure::Silent;
			EndServerLink(world, stage, servers ? goodbye->kind : NetworkFailure::ServerClosed, goodbye->text);
			return;
		}
	}
	EndServerLink(world, stage, NetworkFailure::BadMessage, bad);
}

void ReceiveFromServer(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	if (!session.server) {
		return;
	}
	const std::shared_ptr<ITransport> transport = session.server->transport;
	const ConnectionId connection = session.server->connection;
	for (const TransportEvent& event : transport->Poll()) {
		// An earlier event may have ended the connection, and a ready-made Transport may carry an older one.
		if (!session.server || session.server->connection != connection) {
			return;
		}
		if (std::visit([](const auto& e) { return e.connection; }, event) != connection) {
			continue;
		}
		if (std::holds_alternative<Connected>(event)) {
			transport->Send(connection, Lane::Reliable, session.server->request);
			session.server->requestSent = true;
			UpdateStatus(world, [](NetworkStatus& status) { status.progress = JoinProgress::Joining; });
		}
		else if (const auto* gone = std::get_if<Disconnected>(&event)) {
			const auto kind = session.server->joined ? NetworkFailure::Silent : JoinFailure(gone->kind);
			EndServerLink(world, stage, kind, gone->reason, gone->code);
		}
		else if (const auto* received = std::get_if<Received>(&event)) {
			session.server->traffic.silent = {};
			if (received->lane == Lane::Reliable) {
				session.server->received += static_cast<std::uint32_t>(received->payload.size());
			}
			if (session.server->joined) {
				HandleFromServer(world, stage, received->payload);
			}
			else {
				HandleAnswer(world, stage, received->payload);
			}
		}
	}
	if (session.server
		&& !session.server->joined
		&& world.get<NetworkClock>().now() - session.server->started >= kJoinTimeout) {
		EndServerLink(world, stage, NetworkFailure::ServerNotResponding, "the Server didn't answer in time");
	}
}

// ── hosting ──────────────────────────────────────────────────────────────────

void CarryOutHost(const flecs::world& world, HostOptions options) {
	Session& session = SessionOf(world);
	if (!session.listening.empty() || session.server || world.get<NetworkStatus>().role != NetworkRole::Server) {
		ecs::Log(world).error("[Networking] Host: already {}", session.listening.empty() ? "joined" : "hosting");
		return;
	}
	const auto fail = [&world](const std::string& text) {
		ecs::Log(world).error("[Networking] Host: {}", text);
		UpdateStatus(world, [&](NetworkStatus& status) {
			status.failure = NetworkFailure::NoRoute;
			status.failureText = text;
			status.failureCode.clear();
		});
	};

	std::vector<std::shared_ptr<ITransport>> listening = options.transports;
	for (const TransportAdapter& adapter : session.adapters) {
		if (!adapter.listen) {
			continue;
		}
		auto made = adapter.listen(options, world.get<NetworkSettings>());
		if (!made) {
			fail(made.error());
			return;
		}
		if (*made) {
			listening.push_back(std::move(*made));
		}
	}
	if (listening.empty()) {
		fail("there is nothing to listen on");
		return;
	}
	session.listening = std::move(listening);
	session.encoding = options.encoding;
	session.sendInterval = world.get<NetworkSettings>().sendInterval;
	session.host = std::move(options);
	ShareFixedStep(world, std::nullopt);
	UpdateStatus(world, [](NetworkStatus& status) {
		status.hosting = true;
		status.failure = NetworkFailure::None;
		status.failureText.clear();
		status.failureCode.clear();
	});
}

// The join request: the protocol version, the fingerprint, the game's accept function, then the Client limit.
void HandleJoin(
	const flecs::world& world,
	flecs::world stage,
	const ConnectionId connection,
	const std::span<const std::byte> payload
) {
	Session& session = SessionOf(world);
	const auto frame = DecodeHandshake(payload);
	if (!frame || frame->kind != FrameKind::Join) {
		Drop(world, stage, connection, "it sent something other than a join request first");
		return;
	}
	const auto request = frame->version == kProtocolVersion ? DecodeJoinRequest(frame->body) : std::nullopt;
	if (frame->version != kProtocolVersion || (request && request->fingerprint != BuildFingerprint(world))) {
		Refuse(world, stage, connection, "the Server is running a different version of the game");
		return;
	}
	if (!request) {
		Drop(world, stage, connection, "its join request doesn't decode");
		return;
	}

	std::shared_ptr<void> data;
	if (session.joinData) {
		data = session.joinData->create();
		if (!DecodeBinary(world, session.joinData->type, data.get(), request->joinData)) {
			Drop(world, stage, connection, "its join data doesn't decode");
			return;
		}
		if (session.joinData->accept) {
			const auto address = session.peers.at(connection).transport->RemoteAddress(connection);
			const auto accepted = session.joinData->accept(stage, data.get(), address);
			stage.merge();
			CarryOutKicks(world, stage); // a Client the function kicked no longer counts
			if (!accepted) {
				Refuse(world, stage, connection, accepted.error());
				return;
			}
		}
	}
	if (world.count<Client>() >= session.host.maxClients) {
		Refuse(world, stage, connection, "the Server is full");
		return;
	}

	const flecs::entity client = world.entity();
	if (session.joinData) {
		session.joinData->set(client, data.get());
	}
	Peer& peer = session.peers.at(connection);
	peer.client = client.id();
	peer.reliable.Fix(session.host.fixedPacingWindow);
	// Queued before the Client tag, so what the game sends in its reaction arrives behind the Welcome.
	session.outbox.push_back({
		.transport = peer.transport,
		.connection = connection,
		.frame = EncodeWelcome({
			.tickRate = ecs::HasSingleton<fixed_step::FixedStepConfig>(world)
							? static_cast<std::uint32_t>(world.get<fixed_step::FixedStepConfig>().tick_rate)
							: std::uint32_t{60},
			.sendInterval = static_cast<std::uint32_t>(session.sendInterval),
			.encoding = session.encoding,
			.level = session.level,
			.levelNumber = session.levelNumber,
		}),
	});
	client.add<Client>();
}

void HandleFromClient(
	const flecs::world& world,
	const flecs::world& stage,
	const ConnectionId connection,
	const std::span<const std::byte> payload
) {
	Session& session = SessionOf(world);
	Peer& peer = session.peers.at(connection);
	const auto kind = payload.empty() ? FrameKind{} : static_cast<FrameKind>(payload.front());
	const auto body = payload.empty() ? payload : payload.subspan(1);
	std::string bad = "it sent something that doesn't decode";
	if (kind == FrameKind::Message) {
		const auto error = QueueReceived(world, session.encoding, body, true, peer.client);
		if (!error) {
			return;
		}
		bad = *error;
	}
	else if (kind == FrameKind::KeepAlive && body.empty()) {
		return;
	}
	else if (kind == FrameKind::Confirm) {
		const auto error = ReceiveConfirm(peer, body, world.get<NetworkClock>().now());
		if (!error) {
			return;
		}
		bad = *error;
	}
	else if (kind == FrameKind::LevelReady) {
		if (const auto number = DecodeLevelReady(body)) {
			// One for a Level the Server has since left behind counts for nothing.
			peer.levelReady = *number == session.levelNumber;
			return;
		}
	}
	else if (kind == FrameKind::Goodbye) {
		if (const auto goodbye = DecodeGoodbye(body)) {
			const bool clients = goodbye->kind == NetworkFailure::BadMessage || goodbye->kind == NetworkFailure::Silent;
			EndClient(world, stage, connection, clients ? goodbye->kind : NetworkFailure::Left, goodbye->text);
			return;
		}
	}
	Drop(world, stage, connection, bad);
}

void ReceiveFromClients(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	const auto listening = session.listening;
	for (const std::shared_ptr<ITransport>& transport : listening) {
		for (const TransportEvent& event : transport->Poll()) {
			if (const auto* accepted = std::get_if<Accepted>(&event)) {
				session.peers[accepted->connection] = {.transport = transport};
			}
			else if (const auto* gone = std::get_if<Disconnected>(&event)) {
				EndClient(world, stage, gone->connection, NetworkFailure::Silent, gone->reason);
			}
			else if (const auto* received = std::get_if<Received>(&event)) {
				const auto peer = session.peers.find(received->connection);
				if (peer == session.peers.end()) {
					continue; // dropped by an earlier event
				}
				peer->second.traffic.silent = {};
				if (peer->second.client == 0) {
					HandleJoin(world, stage, received->connection, received->payload);
				}
				else if (world.is_alive(peer->second.client)) {
					HandleFromClient(world, stage, received->connection, received->payload);
				}
			}
		}
	}
}

// ── silence ──────────────────────────────────────────────────────────────────

void ChargeSilence(const flecs::world& world) {
	Session& session = SessionOf(world);
	const std::chrono::microseconds now = world.get<NetworkClock>().now();
	const auto gap = std::min<std::chrono::microseconds>(now - session.lastFrame, kMostSilencePerFrame);
	session.lastFrame = now;
	if (session.server) {
		session.server->traffic.silent += gap;
	}
	for (auto& [connection, peer] : session.peers) {
		peer.traffic.silent += gap;
	}
}

// A Transport that hears the peer's machine knows better than the module, which hears only its game loop.
std::chrono::microseconds
SilentFor(const ITransport& transport, const ConnectionId connection, const Traffic& traffic) {
	return transport.SilentFor(connection).value_or(traffic.silent);
}

void EndSilent(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	const std::chrono::microseconds limit = SilenceLimit(world);
	if (session.server && session.server->joined) {
		const auto silent = SilentFor(*session.server->transport, session.server->connection, session.server->traffic);
		world.get_mut<NetworkStatus>().serverSilenceSeconds = std::chrono::duration<float>(silent).count();
		if (silent >= limit) {
			EndServerLink(world, stage, NetworkFailure::Silent, "nothing arrived from the Server for too long");
		}
	}
	std::vector<ConnectionId> silent;
	for (const auto& [connection, peer] : session.peers) {
		if (SilentFor(*peer.transport, connection, peer.traffic) >= limit) {
			silent.push_back(connection);
		}
	}
	for (const ConnectionId connection : silent) {
		EndClient(world, stage, connection, NetworkFailure::Silent, "nothing arrived from this Client for too long");
	}
}

// ── stopping the program ─────────────────────────────────────────────────────

// Says goodbye and leaves the world whole, for the save. The connections stay open until the other side closes them,
// which shows that the goodbye arrived.
void SayGoodbye(flecs::world& world) {
	Session& session = SessionOf(world);
	if (session.server && session.server->requestSent) {
		FlushOutbox(world, session.server->connection);
		session.server->transport->Send(
			session.server->connection,
			Lane::Reliable,
			EncodeGoodbye(NetworkFailure::Left, "left")
		);
	}
	else if (session.server) {
		session.server->transport->Disconnect(session.server->connection, "left");
		session.server.reset();
	}
	for (const auto& [connection, peer] : session.peers) {
		FlushOutbox(world, connection);
		peer.transport->Send(
			connection,
			Lane::Reliable,
			peer.client == 0 ? EncodeRefused("the Server closed")
							 : EncodeGoodbye(NetworkFailure::ServerClosed, "the Server closed")
		);
	}
}

// Takes no more joiners, and answers true once every other side has closed. Nothing reaches the game any more.
bool GoodbyesArrived(flecs::world& world) {
	Session& session = SessionOf(world);
	for (const std::shared_ptr<ITransport>& transport : session.listening) {
		for (const TransportEvent& event : transport->Poll()) {
			if (const auto* accepted = std::get_if<Accepted>(&event)) {
				transport->Send(accepted->connection, Lane::Reliable, EncodeRefused("the Server closed"));
				transport->Disconnect(accepted->connection, "the Server closed");
			}
			else if (const auto* gone = std::get_if<Disconnected>(&event)) {
				session.peers.erase(gone->connection);
			}
		}
	}
	if (session.server) {
		for (const TransportEvent& event : session.server->transport->Poll()) {
			const auto* gone = std::get_if<Disconnected>(&event);
			if (gone != nullptr && gone->connection == session.server->connection) {
				session.server.reset();
				break;
			}
		}
	}
	return session.peers.empty() && !session.server;
}

// The Client entities go while the world is whole, so the game's observers of that removal can read what they need.
void RemoveAllClients(flecs::world& world) {
	std::vector<flecs::entity> clients;
	world.query_builder<>().with<Client>().build().each([&clients](const flecs::entity client) {
		clients.push_back(client);
	});
	for (const flecs::entity client : clients) {
		client.set<SessionEnd>({.kind = NetworkFailure::ServerClosed, .text = "the world closed"});
		client.remove<Client>();
		client.destruct();
	}
}

// ── the systems ──────────────────────────────────────────────────────────────

void Receive(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	ChargeSilence(world);
	CarryOutKicks(world, stage);
	for (auto& call : std::exchange(session.calls, {})) {
		if (auto* host = std::get_if<HostOptions>(&call)) {
			CarryOutHost(world, std::move(*host));
		}
		else if (auto* join = std::get_if<JoinCall>(&call)) {
			CarryOutJoin(world, std::move(*join));
		}
		else {
			CarryOutLeave(world, stage);
		}
	}
	ReceiveFromServer(world, stage);
	if (session.server && session.server->joined) {
		AdvancePlaybackClock(world, session.replicas);
	}
	ReceiveFromClients(world, stage);
	EndSilent(world, stage);
}

void Send(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	CarryOutKicks(world, stage);
	// A change found, on the Tick, to be one this world can't apply.
	if (session.server && !session.replicas.refused.empty()) {
		const std::string why = session.replicas.refused;
		EndServerLink(world, stage, NetworkFailure::BadMessage, why);
	}
	// A Client entity the game destroyed itself ends its connection too.
	std::vector<ConnectionId> removed;
	for (const auto& [connection, peer] : session.peers) {
		if (peer.client != 0 && !world.is_alive(peer.client)) {
			removed.push_back(connection);
		}
	}
	for (const ConnectionId connection : removed) {
		EndClient(world, stage, connection, NetworkFailure::Kicked, "the Server removed this Client");
	}
	const bool server = world.get<NetworkStatus>().role == NetworkRole::Server;
	const bool serving = server && !session.listening.empty();
	if (server) {
		RegisterReplicas(world, serving);
	}
	if (serving) {
		UpdateVisibility(world); // before anything is made for a Client
		SendSpawns(world);       // ahead of the Messages waiting, which may be addressed to them
	}

	const std::chrono::microseconds now = world.get<NetworkClock>().now();
	const auto keepAlive =
		[&](const std::shared_ptr<ITransport>& transport, const ConnectionId connection, Traffic& traffic) {
			if (std::ranges::contains(session.outbox, connection, &Outgoing::connection)) {
				traffic.lastSent = now;
			}
			else if (now - traffic.lastSent >= kKeepAlive) {
				traffic.lastSent = now;
				session.outbox.push_back({
					.transport = transport,
					.connection = connection,
					.frame = {static_cast<std::byte>(FrameKind::KeepAlive)},
				});
			}
		};
	if (session.server && session.server->joined) {
		keepAlive(session.server->transport, session.server->connection, session.server->traffic);
	}
	for (const Outgoing& outgoing : std::exchange(session.outbox, {})) {
		SendOutgoing(world, outgoing);
	}
	if (server) {
		SendDestroys(world); // behind the Messages waiting, so one about a destroyed entity finds it
	}
	for (auto& [connection, peer] : session.peers) {
		FlushReliable(world, connection, peer);
		// Past the queue, so that a long Full Sync can't make a Server look silent.
		if (peer.client != 0 && now - peer.traffic.lastSent >= kKeepAlive) {
			peer.traffic.lastSent = now;
			const std::byte keepAliveFrame{static_cast<std::byte>(FrameKind::KeepAlive)};
			peer.reliable.SendNow({&keepAliveFrame, 1}, now, HandTo(connection, peer));
		}
	}
	if (serving) {
		SendState(world);
	}
	else {
		SendConfirm(world);
	}
}

bool HasSession(const flecs::world& world) {
	if (ecs::IsRegistered<SessionState>(world)) {
		return true;
	}
	ecs::Log(world).error("[Networking] the networking module isn't imported");
	return false;
}

} // namespace

void RegisterSessions(const flecs::world& world) {
	world.component<NetworkClock>();
	world.component<SessionState>();
	world.component<Controls>().add(flecs::Exclusive);
	// What a Scene's Load spawns for a Client and links there gets the tag afterwards. It is the Client's body, not part
	// of the Level. A level file tags its entities as it makes them, before any link, so those keep it.
	world.observer().with<ecs::LevelEntity>().event(flecs::OnAdd).each([](const flecs::entity entity) {
		if (entity.world().count<Controls>(entity) > 0) {
			entity.remove<ecs::LevelEntity>();
		}
	});
	world.get_mut<core::StopSteps>().steps.push_back(
		{.beforeSave = SayGoodbye, .finished = GoodbyesArrived, .beforeTeardown = RemoveAllClients}
	);
	world.set<NetworkClock>({.now = [] {
		return std::chrono::duration_cast<std::chrono::microseconds>(
			std::chrono::steady_clock::now().time_since_epoch()
		);
	}});
	world.set<SessionState>({.session = std::make_shared<Session>()});

	// Immediate, so a joiner's Client entity and a role change apply before the next event is handled.
	world.system("NetworkReceive")
		.kind(flecs::OnLoad)
		.immediate()
		.run([](flecs::iter& it) {
			Receive(it.world(), it.stage());
			while (it.next()) {}
		})
		.add<ecs::FrameSample>();

	// Immediate for the same reason: a kicked Client's entity goes between one step and the next.
	world.system("NetworkSend").kind(flecs::PostFrame).immediate().run([](flecs::iter& it) {
		Send(it.world(), it.stage());
		while (it.next()) {}
	});
}

void QueueReliable(
	const flecs::world& world,
	Peer& peer,
	const ConnectionId connection,
	const std::span<const std::byte> frame,
	const std::uint32_t about,
	const std::uint32_t part
) {
	const std::size_t largest = std::min(peer.transport->LargestMessage(connection, Lane::Reliable), kPacedPieceBytes);
	if (largest <= kPieceHeader) {
		return; // 0 is a connection that has just closed
	}
	const auto kind = static_cast<FrameKind>(frame.front());
	if (frame.size() <= largest) {
		peer.reliable.Push({.bytes = {frame.begin(), frame.end()}, .kind = kind, .about = about, .part = part});
	}
	else if (frame.size() <= kMaxSplitBytes) {
		std::vector<std::vector<std::byte>> pieces = Split(frame, about, largest);
		for (std::size_t i = 0; i < pieces.size(); ++i) {
			peer.reliable.Push({
				.bytes = std::move(pieces[i]),
				.kind = kind,
				.about = about,
				.first = i == 0,
				.last = i + 1 == pieces.size(),
				.part = part,
			});
		}
	}
	else {
		ecs::Log(world).error(
			"[Replication] A change or spawn of entity {} needs {} bytes, more than a Client accepts ({}); it isn't "
			"sent",
			about,
			frame.size(),
			kMaxSplitBytes
		);
	}
}

void QueueMessageFrame(
	const flecs::world& world,
	const std::shared_ptr<ITransport>& transport,
	const ConnectionId connection,
	const std::vector<std::byte>& message,
	const std::string& type
) {
	if (auto frame = FrameMessage(world, *transport, connection, message, type)) {
		SessionOf(world).outbox.push_back(
			{.transport = transport, .connection = connection, .frame = std::move(*frame)}
		);
	}
}

void QueueTargetedMessage(
	const flecs::world& world,
	const std::shared_ptr<ITransport>& transport,
	const ConnectionId connection,
	TargetedMessage message
) {
	SessionOf(world).outbox.push_back({
		.transport = transport,
		.connection = connection,
		.targeted = std::make_shared<const TargetedMessage>(std::move(message)),
	});
}

void RegisterTransportAdapter(const flecs::world& world, TransportAdapter adapter) {
	if (HasSession(world)) {
		SessionOf(world).adapters.push_back(std::move(adapter));
	}
}

void Host(const flecs::world& world, HostOptions options) {
	if (HasSession(world)) {
		SessionOf(world).calls.emplace_back(std::move(options));
	}
}

void Leave(const flecs::world& world) {
	if (HasSession(world)) {
		SessionOf(world).calls.emplace_back(LeaveCall{});
	}
}

void Kick(const flecs::entity& client, std::string reason) {
	// A connection not accepted yet has no Client, 0, which a null entity would match.
	if (client.id() == 0) {
		spdlog::error("[Networking] Kick: the entity is null"); // it may have no world to log through
		return;
	}
	const flecs::world world = client.world();
	if (HasSession(world)) {
		SessionOf(world).kicks.emplace_back(client.id(), std::move(reason));
	}
}

void SetReplicationFilter(const flecs::world& world, ReplicationFilter filter) {
	if (HasSession(world)) {
		Session& session = SessionOf(world);
		session.filtered = session.filtered || static_cast<bool>(filter);
		session.filter = std::move(filter);
	}
}

void AnnounceLevel(const flecs::world& world, std::string level) {
	if (!HasSession(world)) {
		return;
	}
	if (world.get<NetworkStatus>().role != NetworkRole::Server) {
		ecs::Log(world).error("[Networking] AnnounceLevel: a Remote Client's Level is the Server's to name");
		return;
	}
	Session& session = SessionOf(world);
	session.level = std::move(level);
	++session.levelNumber;
	UpdateStatus(world, [&session](NetworkStatus& status) {
		status.level = session.level;
		status.levelNumber = session.levelNumber;
	});
	ForgetLevelReplicas(world);
	// Queued now, so what is sent about the new Level arrives behind the news of it.
	const std::vector<std::byte> frame = EncodeLevel({.number = session.levelNumber, .name = session.level});
	for (auto& [connection, peer] : session.peers) {
		if (peer.client == 0) {
			continue;
		}
		peer.levelReady = false;
		peer.replication.ForgetSends(); // a Full Sync once the Level is ready
		session.outbox.push_back({.transport = peer.transport, .connection = connection, .frame = frame});
	}
}

void ReportLevelReady(const flecs::world& world, const std::uint32_t levelNumber) {
	if (!HasSession(world)) {
		return;
	}
	Session& session = SessionOf(world);
	if (session.server && session.server->joined) {
		if (levelNumber != world.get<NetworkStatus>().levelNumber) {
			ecs::Log(world).debug(
				"[Networking] Ignored a ready report for Level announcement {}, which the Server has left",
				levelNumber
			);
			return;
		}
		session.outbox.push_back({
			.transport = session.server->transport,
			.connection = session.server->connection,
			.frame = EncodeLevelReady(levelNumber),
		});
	}
}

namespace detail {

void AddJoinDataType(const flecs::world& world, JoinDataType type) {
	if (!HasSession(world)) {
		return;
	}
	Session& session = SessionOf(world);
	if (session.joinData) {
		ecs::Log(world).error("[Networking] RegisterJoinData: the join data type is already set");
		return;
	}
	if (type.type == 0) {
		ecs::Log(world).error("[Networking] RegisterJoinData: the type isn't a registered component");
		return;
	}
	if (const auto encodable = CheckEncodable(world, type.type); !encodable) {
		ecs::Log(world).error("[Networking] RegisterJoinData: {}", encodable.error());
		return;
	}
	session.joinData = std::move(type);
}

void QueueJoin(
	const flecs::world& world,
	JoinTarget target,
	const flecs::entity_t type,
	std::shared_ptr<const void> data
) {
	if (HasSession(world)) {
		SessionOf(world).calls.emplace_back(
			JoinCall{.target = std::move(target), .dataType = type, .data = std::move(data)}
		);
	}
}

} // namespace detail

} // namespace engine::networking
