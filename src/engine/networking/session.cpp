#include "session.hpp"

#include <algorithm>
#include <format>
#include <utility>

#include "engine/ecs/ecs.hpp"
#include "engine/fixed_step/fixed_step_components.hpp"
#include "handshake.hpp"
#include "message_registry.hpp"
#include "network_role.hpp"
#include "session_state.hpp"

namespace engine::networking {

namespace {

constexpr std::chrono::seconds kJoinTimeout{20};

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

// ── joining ──────────────────────────────────────────────────────────────────

void FailJoin(const flecs::world& world, const NetworkFailure failure, const std::string& text) {
	Session& session = SessionOf(world);
	if (session.server) {
		session.server->transport->Disconnect(session.server->connection, "the join was abandoned");
		session.server.reset();
	}
	ecs::Log(world).info("[Networking] Join failed: {}", text);
	UpdateStatus(world, [&](NetworkStatus& status) {
		status.progress = JoinProgress::None;
		status.failure = failure;
		status.failureText = text;
	});
}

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

	UpdateStatus(world, [](NetworkStatus& status) {
		status.progress = JoinProgress::Connecting;
		status.failure = NetworkFailure::None;
		status.failureText.clear();
	});

	std::shared_ptr<ITransport> transport = std::move(call.target.transport);
	if (!transport) {
		const TransportAdapter* adapter = FindAdapter(session, call.target.address);
		if (adapter == nullptr) {
			FailJoin(world, NetworkFailure::NoRoute, std::format("nothing can reach '{}'", call.target.address));
			return;
		}
		auto made = adapter->connect(call.target.address);
		if (!made) {
			FailJoin(world, NetworkFailure::NoRoute, made.error());
			return;
		}
		transport = std::move(*made);
	}
	const auto connection = transport->Connect(call.target.address);
	if (!connection) {
		FailJoin(world, NetworkFailure::NoRoute, connection.error());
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

	// First, so the game can save in its reaction while the world is still its own.
	RemoveLocalClient(world);
	// Through a stage the status and ecs::RunningRole change at once, but which systems are OutOfRole only at the
	// merge. This system is immediate and merges here, so no ServerOnly system runs under the new role in between.
	SetNetworkRole(stage, NetworkRole::RemoteClient);
	stage.merge();
	ShareFixedStep(world, static_cast<int>(welcome.tickRate));
	UpdateStatus(world, [&](NetworkStatus& status) {
		status.progress = JoinProgress::Joined;
		status.level = welcome.level;
	});
}

// The Session is over for a Remote Client. What the world keeps, and how a game learns why, come with Leave.
void LoseServer(const flecs::world& world, const std::string_view why) {
	Session& session = SessionOf(world);
	ecs::Log(world).warn("[Networking] Lost the Server: {}", why);
	session.server->transport->Disconnect(session.server->connection, why);
	session.server.reset();
	session.outbox.clear();
	RestoreFixedStep(world);
	UpdateStatus(world, [](NetworkStatus& status) { status.progress = JoinProgress::None; });
}

void HandleAnswer(const flecs::world& world, flecs::world stage, const std::span<const std::byte> payload) {
	const auto frame = DecodeHandshake(payload);
	if (frame && frame->kind == FrameKind::Refused) {
		if (const auto reason = DecodeRefused(frame->body)) {
			FailJoin(world, NetworkFailure::Refused, *reason);
			return;
		}
	}
	if (frame && frame->kind == FrameKind::Welcome && frame->version == kProtocolVersion) {
		if (const auto welcome = DecodeWelcome(frame->body)) {
			BecomeRemoteClient(world, stage, *welcome);
			return;
		}
	}
	FailJoin(world, NetworkFailure::BadMessage, "the Server's answer doesn't decode");
}

void HandleFromServer(const flecs::world& world, const std::span<const std::byte> payload) {
	if (payload.empty() || static_cast<FrameKind>(payload.front()) != FrameKind::Message) {
		LoseServer(world, "the Server sent something that isn't a Message");
		return;
	}
	if (const auto error = QueueReceived(world, SessionOf(world).encoding, payload.subspan(1), false, 0)) {
		LoseServer(world, *error);
	}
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
			UpdateStatus(world, [](NetworkStatus& status) { status.progress = JoinProgress::Joining; });
		}
		else if (const auto* gone = std::get_if<Disconnected>(&event)) {
			if (session.server->joined) {
				LoseServer(world, gone->reason);
			}
			else {
				FailJoin(world, NetworkFailure::ServerNotResponding, gone->reason);
			}
		}
		else if (const auto* received = std::get_if<Received>(&event)) {
			if (session.server->joined) {
				HandleFromServer(world, received->payload);
			}
			else {
				HandleAnswer(world, stage, received->payload);
			}
		}
	}
	if (session.server
		&& !session.server->joined
		&& world.get<NetworkClock>().now() - session.server->started >= kJoinTimeout) {
		FailJoin(world, NetworkFailure::ServerNotResponding, "the Server didn't answer in time");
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
		});
	};

	std::vector<std::shared_ptr<ITransport>> listening = options.transports;
	for (const TransportAdapter& adapter : session.adapters) {
		if (!adapter.listen) {
			continue;
		}
		auto made = adapter.listen(options);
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
	});
}

// Closes a Client's connection and removes its entity, if it has one.
void DropPeer(const flecs::world& world, const ConnectionId connection, const std::string_view why) {
	Session& session = SessionOf(world);
	const auto found = session.peers.find(connection);
	if (found == session.peers.end()) {
		return;
	}
	const Peer peer = found->second;
	// Forgotten first, so what the game sends as the Client is removed doesn't go to it.
	session.peers.erase(found);
	peer.transport->Disconnect(connection, why);
	if (peer.client != 0 && world.is_alive(peer.client)) {
		world.entity(peer.client).destruct();
	}
}

void Refuse(const flecs::world& world, const ConnectionId connection, const std::string_view reason) {
	ecs::Log(world).info("[Networking] Refused a joiner: {}", reason);
	SessionOf(world).peers.at(connection).transport->Send(connection, Lane::Reliable, EncodeRefused(reason));
	DropPeer(world, connection, reason);
}

void Drop(const flecs::world& world, const ConnectionId connection, const std::string_view why) {
	ecs::Log(world).warn("[Networking] Disconnected a Client: {}", why);
	DropPeer(world, connection, why);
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
		Drop(world, connection, "it sent something other than a join request first");
		return;
	}
	const auto request = frame->version == kProtocolVersion ? DecodeJoinRequest(frame->body) : std::nullopt;
	if (frame->version != kProtocolVersion || (request && request->fingerprint != BuildFingerprint(world))) {
		Refuse(world, connection, "the Server is running a different version of the game");
		return;
	}
	if (!request) {
		Drop(world, connection, "its join request doesn't decode");
		return;
	}

	std::shared_ptr<void> data;
	if (session.joinData) {
		data = session.joinData->create();
		if (!DecodeBinary(world, session.joinData->type, data.get(), request->joinData)) {
			Drop(world, connection, "its join data doesn't decode");
			return;
		}
		if (session.joinData->accept) {
			const auto address = session.peers.at(connection).transport->RemoteAddress(connection);
			const auto accepted = session.joinData->accept(stage, data.get(), address);
			stage.merge(); // a Client the function destroyed no longer counts
			if (!accepted) {
				Refuse(world, connection, accepted.error());
				return;
			}
		}
	}
	if (world.count<Client>() >= session.host.maxClients) {
		Refuse(world, connection, "the Server is full");
		return;
	}

	const flecs::entity client = world.entity();
	if (session.joinData) {
		session.joinData->set(client, data.get());
	}
	Peer& peer = session.peers.at(connection);
	peer.client = client.id();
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
			.level = world.get<NetworkSettings>().level,
		}),
	});
	client.add<Client>();
}

void HandleFromClient(
	const flecs::world& world,
	const ConnectionId connection,
	const std::span<const std::byte> payload
) {
	Session& session = SessionOf(world);
	const flecs::entity_t client = session.peers.at(connection).client;
	const auto kind = payload.empty() ? FrameKind{} : static_cast<FrameKind>(payload.front());
	if (kind == FrameKind::LevelReady && payload.size() == 1) {
		return; // nothing waits for it until Level entities replicate
	}
	if (kind != FrameKind::Message) {
		Drop(world, connection, "it sent something that isn't a Message");
		return;
	}
	if (const auto error = QueueReceived(world, session.encoding, payload.subspan(1), true, client)) {
		Drop(world, connection, *error);
	}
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
				DropPeer(world, gone->connection, gone->reason);
			}
			else if (const auto* received = std::get_if<Received>(&event)) {
				const auto peer = session.peers.find(received->connection);
				if (peer == session.peers.end()) {
					continue; // dropped by an earlier event
				}
				if (peer->second.client == 0) {
					HandleJoin(world, stage, received->connection, received->payload);
				}
				else if (world.is_alive(peer->second.client)) {
					HandleFromClient(world, received->connection, received->payload);
				}
			}
		}
	}
}

// ── the systems ──────────────────────────────────────────────────────────────

void Receive(const flecs::world& world, const flecs::world& stage) {
	Session& session = SessionOf(world);
	for (auto& call : std::exchange(session.calls, {})) {
		if (auto* host = std::get_if<HostOptions>(&call)) {
			CarryOutHost(world, std::move(*host));
		}
		else {
			CarryOutJoin(world, std::move(std::get<JoinCall>(call)));
		}
	}
	ReceiveFromServer(world, stage);
	ReceiveFromClients(world, stage);
}

void Send(const flecs::world& world) {
	Session& session = SessionOf(world);
	for (const Outgoing& outgoing : std::exchange(session.outbox, {})) {
		outgoing.transport->Send(outgoing.connection, Lane::Reliable, outgoing.frame);
	}
	// A Client entity the game destroyed ends its connection, behind what was already sent to it.
	std::erase_if(session.peers, [&world](const auto& entry) {
		const auto& [connection, peer] = entry;
		if (peer.client == 0 || world.is_alive(peer.client)) {
			return false;
		}
		peer.transport->Disconnect(connection, "the Server removed this Client");
		return true;
	});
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

	world.system("NetworkSend").kind(flecs::PostFrame).run([](flecs::iter& it) {
		Send(it.stage());
		while (it.next()) {}
	});
}

void QueueMessageFrame(
	const flecs::world& world,
	const std::shared_ptr<ITransport>& transport,
	const ConnectionId connection,
	const std::vector<std::byte>& message
) {
	std::vector<std::byte> frame;
	frame.reserve(message.size() + 1);
	frame.push_back(static_cast<std::byte>(FrameKind::Message));
	frame.insert(frame.end(), message.begin(), message.end());
	const std::size_t largest = transport->LargestMessage(connection, Lane::Reliable);
	if (frame.size() > largest) {
		// 0 is a connection that has just closed.
		if (largest > 0) {
			ecs::Log(world).error(
				"[Networking] Dropped a Message of {} bytes: the Transport carries {}",
				frame.size(),
				largest
			);
		}
		return;
	}
	SessionOf(world).outbox.push_back({.transport = transport, .connection = connection, .frame = std::move(frame)});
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

void ReportLevelReady(const flecs::world& world) {
	if (!HasSession(world)) {
		return;
	}
	Session& session = SessionOf(world);
	if (session.server && session.server->joined) {
		session.outbox.push_back({
			.transport = session.server->transport,
			.connection = session.server->connection,
			.frame = {static_cast<std::byte>(FrameKind::LevelReady)},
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
