#include "replication.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <utility>
#include <vector>

#include "engine/ecs/ecs.hpp"
#include "engine/fixed_step/fixed_step_components.hpp"
#include "handshake.hpp"
#include "movement.hpp"
#include "session_state.hpp"

namespace engine::networking {

namespace {

// On an entity that was refused replication, so it is reported once.
struct ReplicationRefused {};

constexpr std::size_t kStateHeader = 1 + 4 * sizeof(std::uint32_t);

Session& SessionOf(const flecs::world& world) { return *world.get<SessionState>().session; }

// Movement alone, until component types are replicated too.
const std::array<PartType, 2>& PartTypes() {
	static const std::array<PartType, 2> types = MovementPartTypes();
	return types;
}

Parts Capture(const flecs::world& world, const flecs::entity entity) {
	Parts parts;
	CaptureMovement(world, entity, parts);
	return parts;
}

std::vector<std::byte> Frame(const FrameKind kind) { return {static_cast<std::byte>(kind)}; }

void SendReliable(const flecs::world& world, const Peer& peer, const ConnectionId connection, const auto& frame) {
	const std::size_t largest = peer.transport->LargestMessage(connection, Lane::Reliable);
	if (frame.size() <= largest) {
		peer.transport->Send(connection, Lane::Reliable, frame);
	}
	else if (largest > 0) { // 0 is a connection that has just closed
		ecs::Log(world).error(
			"[Replication] A spawn needs {} bytes, more than the Transport carries ({})",
			frame.size(),
			largest
		);
	}
}

// ── finding the prefab ───────────────────────────────────────────────────────

// A prefab a Client can find by path: named, and not a part of another prefab.
bool IsNamedPrefab(const flecs::entity entity) {
	const flecs::entity parent = entity.parent();
	return entity.has(flecs::Prefab) && entity.name().length() > 0 && !(parent && parent.has(flecs::Prefab));
}

std::string PrefabOf(const flecs::entity entity) {
	for (int32_t i = 0;; ++i) {
		const flecs::entity base = entity.target(flecs::IsA, i);
		if (!base) {
			return {};
		}
		if (IsNamedPrefab(base)) {
			return base.path("::", "").c_str();
		}
	}
}

// ── a Remote Client ──────────────────────────────────────────────────────────

// Runs in Message order, so a Message sent after the Spawn finds the entity.
void Spawn(
	const flecs::world& world,
	flecs::world& stage,
	const NetworkId id,
	const std::string& prefabPath,
	const Parts& parts
) {
	const flecs::entity prefab = world.lookup(prefabPath.c_str());
	if (!prefab || !prefab.has(flecs::Prefab)) {
		return; // the game has destroyed it since the Spawn arrived
	}
	const flecs::entity_t entity = stage.entity().is_a(prefab.id()).id();
	stage.merge(); // so the instance has the prefab's components
	if (!world.is_alive(entity)) {
		return;
	}
	WriteMovement(world, stage, entity, parts);
	stage.merge();
	if (!world.is_alive(entity)) {
		return;
	}
	// Last, so an observer of it sees the entity in place.
	stage.entity(entity).set<NetworkIdentity>({.id = id});
	ClientReplication& client = SessionOf(world).replicas;
	client.entities[id] = entity;
	client.shown[id] = parts;
}

void Destroy(const flecs::world& world, flecs::world& stage, const NetworkId id) {
	ClientReplication& client = SessionOf(world).replicas;
	const auto found = client.entities.find(id);
	if (found != client.entities.end() && world.is_alive(found->second)) {
		stage.entity(found->second).destruct();
	}
	client.entities.erase(id);
	client.shown.erase(id);
}

void QueueAction(const flecs::world& world, std::function<void(const flecs::world&, flecs::world&)> apply) {
	world.get_mut<MessageState>().pending.push_back({.remote = true, .apply = std::move(apply)});
}

// Writes what has changed in the received state to the world, on the Tick.
void WriteReceived(const flecs::world& world, flecs::world stage) {
	ClientReplication& client = SessionOf(world).replicas;
	if (!client.unwritten) {
		return;
	}
	client.unwritten = false;
	for (const auto& [id, parts] : client.received) {
		const auto found = client.entities.find(id);
		if (found == client.entities.end() || !world.is_alive(found->second)) {
			continue;
		}
		Parts& shown = client.shown[id];
		Parts changed;
		std::ranges::copy_if(parts, std::back_inserter(changed), [&shown](const Part& part) {
			return !std::ranges::contains(shown, part);
		});
		if (!changed.empty()) {
			WriteMovement(world, stage, found->second, changed);
		}
		shown = parts;
	}
	stage.merge();
}

// Every part of the newest send has arrived.
void ApplySend(ClientReplication& client) {
	const ClientReplication::Assembly send = std::exchange(client.assembly, {});
	LatestState state;
	if (send.baseline != 0) {
		const auto base = std::ranges::find(client.history, send.baseline, &SentState::tick);
		if (base == client.history.end()) {
			return; // not confirmed, so the Server moves on to a Full Sync
		}
		state = *base->state;
		std::erase_if(state, [&client](const auto& entry) { return !client.known.contains(entry.first); });
	}
	bool whole = true;
	for (const auto& [index, changes] : send.parts) {
		for (const EntityChange& change : changes) {
			// One not spawned yet, or gone. A later send covers it, as this one is never a Baseline.
			if (!client.known.contains(change.id)) {
				whole = false;
				continue;
			}
			ApplyParts(state[change.id], change.parts);
		}
	}
	client.newestTick = send.tick;
	client.received = state;
	client.unwritten = true;
	if (!whole) {
		return;
	}
	// The Server's Baseline only moves forward, and is at most a history of sends behind.
	std::erase_if(client.history, [&send](const SentState& sent) { return sent.tick < send.baseline; });
	client.history.push_back({.tick = send.tick, .state = std::make_shared<const LatestState>(std::move(state))});
	while (client.history.size() > kSendHistory + 1) {
		client.history.pop_front();
	}
	client.toConfirm = send.tick;
}

// ── a Server ─────────────────────────────────────────────────────────────────

// The Latest state messages of one send to one Client. An entity too large for a message is left out, of `state` too.
std::vector<std::vector<std::byte>> PackState(
	const flecs::world& world,
	const Session& session,
	const std::uint32_t tick,
	const SentState* baseline,
	std::shared_ptr<const LatestState>& state,
	const std::set<NetworkId>& spawned,
	const std::size_t largest
) {
	std::vector<std::vector<std::byte>> bodies(1);
	std::vector<NetworkId> leftOut;
	std::vector<std::byte> bytes;
	for (const auto& [id, parts] : *state) {
		if (!spawned.contains(id)) {
			leftOut.push_back(id);
			continue;
		}
		const Parts* before = nullptr;
		if (baseline != nullptr) {
			const auto found = baseline->state->find(id);
			before = found == baseline->state->end() ? nullptr : &found->second;
		}
		const EntityChange change{.id = id, .parts = DiffParts(parts, before)};
		if (change.parts.empty()) {
			continue;
		}
		bytes.clear();
		AppendEntity(bytes, PartTypes(), session.encoding, change);
		if (kStateHeader + bytes.size() > largest) {
			std::string names;
			for (const PartChange& part : change.parts) {
				names += (names.empty() ? "" : ", ") + PartTypes()[part.type].name;
			}
			ecs::Log(world).error(
				"[Replication] Entity {} needs {} bytes for {}, more than one unreliable Message carries ({}); its "
				"state isn't sent",
				static_cast<std::uint32_t>(id),
				kStateHeader + bytes.size(),
				names,
				largest
			);
			leftOut.push_back(id);
			continue;
		}
		if (kStateHeader + bodies.back().size() + bytes.size() > largest) {
			bodies.emplace_back();
		}
		bodies.back().insert(bodies.back().end(), bytes.begin(), bytes.end());
	}
	if (!leftOut.empty()) {
		auto sent = std::make_shared<LatestState>(*state);
		for (const NetworkId id : leftOut) {
			sent->erase(id);
		}
		state = std::move(sent);
	}

	std::vector<std::vector<std::byte>> messages;
	messages.reserve(bodies.size());
	for (std::size_t i = 0; i < bodies.size(); ++i) {
		std::vector<std::byte> message = Frame(FrameKind::State);
		AppendUint32(message, tick);
		AppendUint32(message, baseline == nullptr ? 0 : baseline->tick);
		AppendUint32(message, static_cast<std::uint32_t>(i));
		AppendUint32(message, static_cast<std::uint32_t>(bodies.size()));
		message.insert(message.end(), bodies[i].begin(), bodies[i].end());
		messages.push_back(std::move(message));
	}
	return messages;
}

void SendStateTo(
	const flecs::world& world,
	Peer& peer,
	const ConnectionId connection,
	const std::uint32_t tick,
	const std::shared_ptr<const LatestState>& current
) {
	const std::size_t largest = peer.transport->LargestMessage(connection, Lane::Unreliable);
	if (largest == 0) {
		return;
	}
	PeerReplication& replication = peer.replication;
	const auto found = std::ranges::find(replication.history, replication.confirmed, &SentState::tick);
	const SentState* baseline = found == replication.history.end() ? nullptr : &*found;

	std::shared_ptr<const LatestState> state = current;
	const std::vector<std::vector<std::byte>> messages =
		PackState(world, SessionOf(world), tick, baseline, state, replication.spawned, largest);
	// With nothing different and no send unconfirmed, the Client already shows this. An unconfirmed one may have shown
	// it something since changed back, so then even an empty send goes.
	const bool nothing = messages.size() == 1 && messages.front().size() == kStateHeader;
	const bool outstanding = !replication.history.empty() && replication.history.back().tick != replication.confirmed;
	if (nothing && !outstanding && (baseline != nullptr || state->empty())) {
		return;
	}
	for (const std::vector<std::byte>& message : messages) {
		peer.transport->Send(connection, Lane::Unreliable, message);
	}
	replication.history.push_back({.tick = tick, .state = std::move(state)});
	while (replication.history.size() > kSendHistory) {
		replication.history.pop_front();
	}
}

} // namespace

void RegisterReplication(const flecs::world& world) {
	world.component<Replicated>();
	world.component<NoMovementReplication>();
	world.component<ReplicationRefused>();
	// A copy of a replicated entity is another entity, without its Network Id.
	world.component<NetworkIdentity>().member<std::uint32_t>("id").add(flecs::OnInstantiate, flecs::DontInherit);

	// On the Tick, in its first phase, so the game's systems and prediction see the Server's state.
	world.system("NetworkApplyState")
		.kind(flecs::OnLoad)
		.immediate()
		.run([](flecs::iter& it) {
			WriteReceived(it.world(), it.stage());
			while (it.next()) {}
		})
		.add<ecs::FixedStep>()
		.add<ecs::RemoteClientOnly>();
}

void HashPrefabs(const flecs::world& world, Fingerprint& fingerprint) {
	std::vector<std::string> names;
	world.each(flecs::Prefab, [&names](const flecs::entity prefab) {
		if (IsNamedPrefab(prefab) && prefab.has<Replicated>()) {
			names.emplace_back(prefab.path("::", "").c_str());
		}
	});
	std::ranges::sort(names);
	fingerprint.Add(static_cast<std::uint64_t>(names.size()));
	for (const std::string& name : names) {
		fingerprint.Add(name);
	}
}

void RegisterReplicas(const flecs::world& world) {
	ServerReplication& server = SessionOf(world).authority;
	std::vector<flecs::entity_t> found;
	world.each(world.id<Replicated>(), [&](const flecs::entity entity) {
		// A Level's own entities aren't spawned: every world loads them.
		if (!server.ids.contains(entity.id())
			&& !entity.has(flecs::Prefab)
			&& !entity.has(flecs::Disabled)
			&& !entity.has<ecs::LevelEntity>()
			&& !entity.has<ReplicationRefused>()) {
			found.push_back(entity.id());
		}
	});
	for (const flecs::entity_t id : found) {
		const flecs::entity entity = world.entity(id);
		std::string prefab = PrefabOf(entity);
		if (prefab.empty()) {
			ecs::Log(world).error(
				"[Replication] '{}' ({}) is Replicated but is from neither a named prefab nor the Level",
				entity.path().c_str(),
				id
			);
			entity.add<ReplicationRefused>();
			continue;
		}
		const auto network = static_cast<NetworkId>(++server.lastId);
		server.replicas[network] = {.entity = id, .prefab = std::move(prefab)};
		server.ids[id] = network;
		entity.set<NetworkIdentity>({.id = network});
	}
}

void SendSpawns(const flecs::world& world) {
	Session& session = SessionOf(world);
	for (auto& [connection, peer] : session.peers) {
		if (peer.client == 0 || !peer.levelReady) {
			continue;
		}
		for (const auto& [id, replica] : session.authority.replicas) {
			if (!world.is_alive(replica.entity) || !peer.replication.spawned.insert(id).second) {
				continue;
			}
			EntityChange first{.id = id, .parts = DiffParts(Capture(world, world.entity(replica.entity)), nullptr)};
			std::vector<std::byte> frame = Frame(FrameKind::Spawn);
			AppendString(frame, replica.prefab);
			AppendEntity(frame, PartTypes(), session.encoding, first);
			SendReliable(world, peer, connection, frame);
		}
	}
}

void SendDestroys(const flecs::world& world) {
	Session& session = SessionOf(world);
	ServerReplication& server = session.authority;
	std::vector<NetworkId> gone;
	for (const auto& [id, replica] : server.replicas) {
		const flecs::entity entity = world.entity(replica.entity);
		if (!world.is_alive(replica.entity) || !entity.has<Replicated>() || entity.has(flecs::Disabled)) {
			gone.push_back(id);
		}
	}
	for (const NetworkId id : gone) {
		const flecs::entity_t entity = server.replicas[id].entity;
		if (world.is_alive(entity)) {
			world.entity(entity).remove<NetworkIdentity>();
		}
		server.ids.erase(entity);
		server.replicas.erase(id);
		std::vector<std::byte> frame = Frame(FrameKind::Destroy);
		AppendUint32(frame, static_cast<std::uint32_t>(id));
		for (auto& [connection, peer] : session.peers) {
			if (peer.replication.spawned.erase(id) > 0) {
				SendReliable(world, peer, connection, frame);
			}
		}
	}
}

void SendState(const flecs::world& world) {
	Session& session = SessionOf(world);
	if (!ecs::HasSingleton<fixed_step::FixedStepState>(world)) {
		return;
	}
	const auto tick = static_cast<std::uint32_t>(world.get<fixed_step::FixedStepState>().tick);
	const auto ready = [](const auto& entry) { return entry.second.client != 0 && entry.second.levelReady; };
	if (tick == 0 || tick < session.authority.nextSendTick || std::ranges::none_of(session.peers, ready)) {
		return;
	}
	session.authority.nextSendTick = tick + static_cast<std::uint32_t>(std::max(session.sendInterval, 1));

	// Captured once for all of them.
	auto current = std::make_shared<LatestState>();
	for (const auto& [id, replica] : session.authority.replicas) {
		if (world.is_alive(replica.entity)) {
			current->emplace(id, Capture(world, world.entity(replica.entity)));
		}
	}
	for (auto& [connection, peer] : session.peers) {
		if (peer.client != 0 && peer.levelReady) {
			SendStateTo(world, peer, connection, tick, current);
		}
	}
}

bool ReceiveConfirm(Peer& peer, std::span<const std::byte> body) {
	const auto tick = TakeUint32(body);
	if (!tick || !body.empty()) {
		return false;
	}
	PeerReplication& replication = peer.replication;
	if (*tick > replication.confirmed && std::ranges::contains(replication.history, *tick, &SentState::tick)) {
		replication.confirmed = *tick;
		std::erase_if(replication.history, [&](const SentState& sent) { return sent.tick < *tick; });
	}
	return true;
}

std::optional<std::string> ReceiveSpawn(const flecs::world& world, std::span<const std::byte> body) {
	Session& session = SessionOf(world);
	auto prefab = TakeString(body);
	const auto first = prefab ? TakeEntity(body, PartTypes(), session.encoding) : std::nullopt;
	if (!first || !body.empty()) {
		return "a spawn from the Server doesn't decode";
	}
	const flecs::entity found = world.lookup(prefab->c_str());
	if (!found || !found.has(flecs::Prefab)) {
		std::string why = std::format("there is no prefab '{}' to spawn", *prefab);
		ecs::Log(world).error("[Replication] {}", why);
		return why;
	}
	Parts parts;
	ApplyParts(parts, first->parts);
	session.replicas.known.insert(first->id);
	QueueAction(
		world,
		[id = first->id,
		 prefab = std::move(*prefab),
		 parts = std::move(parts)](const flecs::world& real, flecs::world& stage) {
			Spawn(real, stage, id, prefab, parts);
		}
	);
	return std::nullopt;
}

bool ReceiveDestroy(const flecs::world& world, std::span<const std::byte> body) {
	const auto value = TakeUint32(body);
	if (!value || !body.empty()) {
		return false;
	}
	const auto id = static_cast<NetworkId>(*value);
	SessionOf(world).replicas.known.erase(id);
	QueueAction(world, [id](const flecs::world& real, flecs::world& stage) { Destroy(real, stage, id); });
	return true;
}

bool ReceiveState(const flecs::world& world, std::span<const std::byte> body) {
	Session& session = SessionOf(world);
	const auto tick = TakeUint32(body);
	const auto baseline = TakeUint32(body);
	const auto index = TakeUint32(body);
	const auto count = TakeUint32(body);
	if (!count || *index >= *count) {
		return false;
	}
	std::vector<EntityChange> changes;
	while (!body.empty()) {
		auto change = TakeEntity(body, PartTypes(), session.encoding);
		if (!change) {
			return false;
		}
		changes.push_back(std::move(*change));
	}
	ClientReplication& client = session.replicas;
	// A send older than one already shown, or than one being put together, is of no use any more.
	if (*tick <= client.newestTick || *tick < client.assembly.tick) {
		return true;
	}
	if (*tick > client.assembly.tick) {
		client.assembly = {.tick = *tick, .baseline = *baseline, .count = *count};
	}
	client.assembly.parts.insert_or_assign(*index, std::move(changes));
	if (client.assembly.parts.size() >= client.assembly.count) {
		ApplySend(client);
	}
	return true;
}

void SendConfirm(const flecs::world& world) {
	Session& session = SessionOf(world);
	const std::uint32_t tick = std::exchange(session.replicas.toConfirm, 0);
	if (tick == 0 || !session.server || !session.server->joined) {
		return;
	}
	std::vector<std::byte> frame = Frame(FrameKind::Confirm);
	AppendUint32(frame, tick);
	session.server->transport->Send(session.server->connection, Lane::Unreliable, frame);
}

void ForgetReplicas(const flecs::world& world) {
	Session& session = SessionOf(world);
	const ClientReplication client = std::exchange(session.replicas, {});
	for (const auto& [id, entity] : client.entities) {
		if (world.is_alive(entity)) {
			world.entity(entity).destruct();
		}
	}
	world.remove_all<NetworkIdentity>();
	session.authority.replicas.clear();
	session.authority.ids.clear();
}

NetworkId IdOf(const flecs::world& world, const flecs::entity_t entity) {
	if (entity == 0 || !world.is_alive(entity)) {
		return NetworkId::None;
	}
	const auto* identity = world.entity(entity).try_get<NetworkIdentity>();
	return identity == nullptr ? NetworkId::None : identity->id;
}

flecs::entity_t ResolveTarget(const flecs::world& world, const PendingMessage& pending) {
	// The Local Client names the entity itself.
	if (pending.targetEntity != 0) {
		return world.is_alive(pending.targetEntity) ? pending.targetEntity : 0;
	}
	const Session& session = SessionOf(world);
	flecs::entity_t entity = 0;
	if (world.get<NetworkStatus>().role == NetworkRole::RemoteClient) {
		const auto found = session.replicas.entities.find(pending.targetId);
		entity = found == session.replicas.entities.end() ? 0 : found->second;
	}
	else {
		const auto found = session.authority.replicas.find(pending.targetId);
		entity = found == session.authority.replicas.end() ? 0 : found->second.entity;
		if (pending.remote) {
			const auto peer =
				std::ranges::find(session.peers, pending.client, [](const auto& entry) { return entry.second.client; });
			if (peer == session.peers.end() || !peer->second.replication.spawned.contains(pending.targetId)) {
				return 0;
			}
		}
	}
	return entity != 0 && world.is_alive(entity) ? entity : 0;
}

} // namespace engine::networking
