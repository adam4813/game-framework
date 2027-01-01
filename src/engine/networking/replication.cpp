#include "replication.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "component_parts.hpp"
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

Parts Capture(const flecs::world& world, const flecs::entity entity, std::set<flecs::entity_t>& had) {
	Parts parts;
	CaptureMovement(world, entity, parts);
	CaptureComponents(world, entity, had, parts);
	return parts;
}

void WriteParts(
	const flecs::world& world,
	const flecs::world& stage,
	const flecs::entity_t entity,
	const Parts& changed
) {
	WriteMovement(world, stage, entity, changed);
	WriteComponents(world, stage, entity, changed);
}

std::vector<std::byte> Frame(const FrameKind kind) { return {static_cast<std::byte>(kind)}; }

void SendReliable(const flecs::world& world, const Peer& peer, const ConnectionId connection, const auto& frame) {
	const std::size_t largest = peer.transport->LargestMessage(connection, Lane::Reliable);
	if (frame.size() <= largest) {
		peer.transport->Send(connection, Lane::Reliable, frame);
	}
	else if (largest > 0) { // 0 is a connection that has just closed
		ecs::Log(world).error(
			"[Replication] A spawn or bind needs {} bytes, more than the Transport carries ({})",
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

// ── finding what a Client already has ────────────────────────────────────────

// The names from `ancestor`, not included, down to `entity`; a null ancestor is the world's root. Nothing when a step
// has no name, or `ancestor` isn't above `entity`.
std::optional<std::string> NamePath(const flecs::entity entity, const flecs::entity_t ancestor) {
	std::string path;
	for (flecs::entity step = entity; step.id() != ancestor; step = step.parent()) {
		if (!step || step.name().length() == 0) {
			return std::nullopt;
		}
		path = path.empty() ? std::string(step.name().c_str()) : std::format("{}::{}", step.name().c_str(), path);
		if (!step.parent()) {
			return ancestor == 0 ? std::optional{path} : std::nullopt;
		}
	}
	return path;
}

// The child at `path` in a prefab that `instance` is from, or null.
flecs::entity BroughtBy(const flecs::entity instance, const std::string& path) {
	for (int32_t i = 0;; ++i) {
		const flecs::entity base = instance.target(flecs::IsA, i);
		if (!base) {
			return {};
		}
		const flecs::entity child = base.lookup(path.c_str());
		if (child && NamePath(child, base.id()) == path) {
			return child;
		}
		if (const flecs::entity further = BroughtBy(base, path)) {
			return further;
		}
	}
}

bool InPrefab(const flecs::entity entity) {
	for (flecs::entity step = entity; step; step = step.parent()) {
		if (step.has(flecs::Prefab)) {
			return true;
		}
	}
	return false;
}

int Depth(flecs::entity entity) {
	int depth = 0;
	while ((entity = entity.parent())) {
		++depth;
	}
	return depth;
}

// How each Client will come by a newly replicated entity. The error says why it can't.
std::expected<ServerReplication::Replica, std::string>
Describe(const flecs::world& world, const ServerReplication& server, const flecs::entity entity) {
	ServerReplication::Replica replica{.entity = entity.id()};
	const std::string unnamed = "is bound by its name path, which has a step with no name";
	NoteOwned(world, entity, replica.had);
	if (entity.has<ecs::LevelEntity>()) {
		const auto path = NamePath(entity, 0);
		if (!path) {
			return std::unexpected(unnamed);
		}
		replica.path = *path;
		replica.level = true;
		return replica;
	}
	bool unnamedUnderReplica = false;
	for (flecs::entity above = entity.parent(); above; above = above.parent()) {
		const auto found = server.ids.find(above.id());
		if (found == server.ids.end()) {
			continue;
		}
		const auto path = NamePath(entity, above.id());
		if (!path) {
			unnamedUnderReplica = true;
			continue;
		}
		if (const flecs::entity source = BroughtBy(above, *path)) {
			NoteGivenBy(world, source, replica.had);
			replica.path = *path;
			replica.anchor = found->second;
			replica.level = server.replicas.at(found->second).level;
			return replica;
		}
	}
	replica.prefab = PrefabOf(entity);
	if (replica.prefab.empty()) {
		return std::unexpected(
			unnamedUnderReplica ? unnamed : std::string("is from neither a named prefab nor the Level")
		);
	}
	for (int32_t i = 0; const flecs::entity base = entity.target(flecs::IsA, i); ++i) {
		NoteGivenBy(world, base, replica.had);
	}
	return replica;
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
	WriteParts(world, stage, entity, parts);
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

// As Spawn, for an entity this world already has. `level` is the number of the Level it is part of, if it is.
void Bind(
	const flecs::world& world,
	flecs::world& stage,
	const NetworkId id,
	const NetworkId anchor,
	const std::string& path,
	const Parts& parts,
	const std::optional<std::uint32_t> level
) {
	ClientReplication& client = SessionOf(world).replicas;
	if (level && *level != client.levelNumber) {
		return; // the Server has left that Level since
	}
	flecs::entity found;
	if (anchor == NetworkId::None) {
		found = world.lookup(path.c_str());
	}
	else if (
		const auto above = client.entities.find(anchor); above != client.entities.end() && world.is_alive(above->second)
	) {
		found = world.entity(above->second).lookup(path.c_str());
	}
	if (!found) {
		ecs::Log(world).warn("[Replication] There is no '{}' here to bind, so it is ignored", path);
		return;
	}
	const flecs::entity_t entity = found.id();
	WriteParts(world, stage, entity, parts);
	stage.merge();
	if (!world.is_alive(entity)) {
		return;
	}
	stage.entity(entity).set<NetworkIdentity>({.id = id});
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
			WriteParts(world, stage, found->second, changed);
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

// One entity's changes since `before`, encoded, or nothing when there are none. Components that don't fit `space`
// bytes are left out, the largest first, and `trimmed` then holds the parts without them. Nullopt when even that
// doesn't fit.
std::optional<std::vector<std::byte>> EncodeFitting(
	const flecs::world& world,
	Session& session,
	const NetworkId id,
	const Parts& parts,
	const Parts* before,
	const std::size_t space,
	std::optional<Parts>& trimmed
) {
	const std::vector<PartType>& types = PartTypes(world);
	EntityChange change{.id = id, .parts = DiffParts(parts, before)};
	std::vector<std::byte> bytes;
	while (!change.parts.empty()) {
		bytes.clear();
		AppendEntity(world, bytes, types, session.encoding, change);
		if (bytes.size() <= space) {
			return bytes;
		}
		const auto weight = [](const Part& part) {
			return part.type < kFirstComponentPart || part.removed ? std::size_t{0} : part.bytes.size() + 1;
		};
		const auto largest = std::ranges::max_element(change.parts, {}, weight);
		if (weight(*largest) == 0) {
			ecs::Log(world).error(
				"[Replication] Entity {} needs {} bytes, more than one unreliable Message carries; its state isn't "
				"sent",
				static_cast<std::uint32_t>(id),
				bytes.size()
			);
			return std::nullopt;
		}
		const PartId type = largest->type;
		if (session.authority.tooLarge.emplace(id, type).second) {
			const auto& replica = session.authority.replicas.at(id);
			ecs::Log(world).error(
				"[Replication] {} on '{}' doesn't fit: the entity's state needs {} bytes and one unreliable Message "
				"carries {}. The component is left out",
				types[type].name,
				world.entity(replica.entity).path().c_str(),
				bytes.size(),
				space
			);
		}
		change.parts.erase(largest);
		if (!trimmed) {
			trimmed = parts;
		}
		std::erase_if(*trimmed, [type](const Part& part) { return part.type == type; });
	}
	return std::vector<std::byte>{};
}

// The Latest state messages of one send to one Client. What is too large for a message is left out, of `state` too.
std::vector<std::vector<std::byte>> PackState(
	const flecs::world& world,
	Session& session,
	const std::uint32_t tick,
	const SentState* baseline,
	std::shared_ptr<const LatestState>& state,
	const std::set<NetworkId>& spawned,
	const std::size_t largest
) {
	std::vector<std::vector<std::byte>> bodies(1);
	std::vector<NetworkId> leftOut;
	std::vector<std::pair<NetworkId, Parts>> trimmedParts;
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
		std::optional<Parts> trimmed;
		const auto bytes = EncodeFitting(world, session, id, parts, before, largest - kStateHeader, trimmed);
		if (!bytes) {
			leftOut.push_back(id);
			continue;
		}
		if (trimmed) {
			trimmedParts.emplace_back(id, std::move(*trimmed));
		}
		if (kStateHeader + bodies.back().size() + bytes->size() > largest) {
			bodies.emplace_back();
		}
		bodies.back().insert(bodies.back().end(), bytes->begin(), bytes->end());
	}
	if (!leftOut.empty() || !trimmedParts.empty()) {
		auto sent = std::make_shared<LatestState>(*state);
		for (const NetworkId id : leftOut) {
			sent->erase(id);
		}
		for (auto& [id, parts] : trimmedParts) {
			(*sent)[id] = std::move(parts);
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
	if (largest <= kStateHeader) {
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

void RegisterReplicas(const flecs::world& world, const bool identify) {
	ServerReplication& server = SessionOf(world).authority;
	std::vector<std::pair<int, flecs::entity_t>> found;
	world.each(world.id<Replicated>(), [&](const flecs::entity entity) {
		if (!server.ids.contains(entity.id())
			&& !entity.has(flecs::Disabled)
			&& !entity.has<ReplicationRefused>()
			&& !InPrefab(entity)) {
			found.emplace_back(Depth(entity), entity.id());
		}
	});
	// An entity before what is under it, which may be bound by a path from it.
	std::ranges::sort(found);
	for (const auto& [depth, id] : found) {
		const flecs::entity entity = world.entity(id);
		auto replica = Describe(world, server, entity);
		if (!replica) {
			ecs::Log(world)
				.error("[Replication] '{}' ({}) is Replicated but {}", entity.path().c_str(), id, replica.error());
			entity.add<ReplicationRefused>();
			continue;
		}
		if (!replica->path.empty()) {
			// What has taken a destroyed one's name is not destroyed.
			std::erase_if(server.replicas, [&replica](const auto& entry) {
				return entry.second.gone
					   && entry.second.anchor == replica->anchor
					   && entry.second.path == replica->path;
			});
		}
		const auto network = static_cast<NetworkId>(++server.lastId);
		server.replicas[network] = std::move(*replica);
		server.ids[id] = network;
	}
	if (!identify) {
		return;
	}
	for (const auto& [id, replica] : server.replicas) {
		if (replica.gone || !world.is_alive(replica.entity)) {
			continue;
		}
		const flecs::entity entity = world.entity(replica.entity);
		if (!entity.has<NetworkIdentity>()) {
			entity.set<NetworkIdentity>({.id = id});
		}
	}
}

void ForgetLevelReplicas(const flecs::world& world) {
	Session& session = SessionOf(world);
	ServerReplication& server = session.authority;
	std::erase_if(server.replicas, [&](const std::pair<const NetworkId, ServerReplication::Replica>& entry) {
		const auto& [id, replica] = entry;
		if (!replica.level) {
			return false;
		}
		if (!replica.gone && world.is_alive(replica.entity)) {
			world.entity(replica.entity).remove<NetworkIdentity>();
		}
		server.ids.erase(replica.entity);
		for (auto& [connection, peer] : session.peers) {
			peer.replication.spawned.erase(id);
		}
		return true;
	});
}

void SendSpawns(const flecs::world& world) {
	Session& session = SessionOf(world);
	for (auto& [connection, peer] : session.peers) {
		if (peer.client == 0 || !peer.levelReady) {
			continue;
		}
		const std::size_t unreliable = peer.transport->LargestMessage(connection, Lane::Unreliable);
		if (unreliable <= kStateHeader) {
			continue;
		}
		for (auto& [id, replica] : session.authority.replicas) {
			const bool alive = !replica.gone && world.is_alive(replica.entity);
			if ((!alive && !replica.gone) || !peer.replication.spawned.insert(id).second) {
				continue;
			}
			std::vector<std::byte> frame;
			if (replica.path.empty()) {
				frame = Frame(FrameKind::Spawn);
				AppendString(frame, replica.prefab);
			}
			else {
				frame = Frame(FrameKind::Bind);
				AppendUint32(frame, static_cast<std::uint32_t>(replica.anchor));
				AppendString(frame, replica.path);
			}
			const Parts parts = alive ? Capture(world, world.entity(replica.entity), replica.had) : Parts{};
			// The same limit as its Latest state, so a component too large for that isn't sent once and left stale.
			std::optional<Parts> trimmed;
			const auto first = EncodeFitting(world, session, id, parts, nullptr, unreliable - kStateHeader, trimmed);
			if (first && !first->empty()) {
				frame.insert(frame.end(), first->begin(), first->end());
			}
			else {
				AppendEntity(world, frame, PartTypes(world), session.encoding, {.id = id});
			}
			SendReliable(world, peer, connection, frame);
			if (replica.gone) {
				std::vector<std::byte> destroy = Frame(FrameKind::Destroy);
				AppendUint32(destroy, static_cast<std::uint32_t>(id));
				SendReliable(world, peer, connection, destroy);
			}
		}
	}
}

void SendDestroys(const flecs::world& world) {
	Session& session = SessionOf(world);
	ServerReplication& server = session.authority;
	const auto tell = [&](const NetworkId id, Peer& peer, const ConnectionId connection) {
		std::vector<std::byte> frame = Frame(FrameKind::Destroy);
		AppendUint32(frame, static_cast<std::uint32_t>(id));
		SendReliable(world, peer, connection, frame);
	};
	std::vector<NetworkId> over;
	bool lost = false;
	for (auto& [id, replica] : server.replicas) {
		if (replica.gone) {
			continue;
		}
		const bool alive = world.is_alive(replica.entity);
		const flecs::entity entity = world.entity(replica.entity);
		if (alive && entity.has<Replicated>() && !entity.has(flecs::Disabled)) {
			continue;
		}
		server.ids.erase(replica.entity);
		if (alive) {
			entity.remove<NetworkIdentity>();
		}
		// One a Client had before is destroyed there only if it is destroyed here, and remembered for later joiners.
		if (!replica.path.empty() && !alive) {
			replica.gone = true;
			lost = true;
			for (auto& [connection, peer] : session.peers) {
				if (peer.replication.spawned.contains(id)) {
					tell(id, peer, connection);
				}
			}
			continue;
		}
		over.push_back(id);
	}
	for (const NetworkId id : over) {
		const bool spawned = server.replicas.at(id).path.empty();
		server.replicas.erase(id);
		lost = true;
		for (auto& [connection, peer] : session.peers) {
			if (peer.replication.spawned.erase(id) > 0 && spawned) {
				tell(id, peer, connection);
			}
		}
	}
	if (!lost) {
		return;
	}
	// A destroyed one that went with what was above it needs no word of its own.
	std::vector<NetworkId> covered;
	for (const auto& [id, replica] : server.replicas) {
		if (!replica.gone) {
			continue;
		}
		const auto above = server.replicas.find(replica.anchor);
		const bool anchorGone =
			replica.anchor != NetworkId::None && (above == server.replicas.end() || above->second.gone);
		const bool under = std::ranges::any_of(server.replicas, [&replica](const auto& other) {
			return other.second.gone
				   && other.second.anchor == replica.anchor
				   && replica.path.starts_with(other.second.path + "::");
		});
		if (anchorGone || under) {
			covered.push_back(id);
		}
	}
	for (const NetworkId id : covered) {
		server.replicas.erase(id);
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
	for (auto& [id, replica] : session.authority.replicas) {
		if (!replica.gone && world.is_alive(replica.entity)) {
			current->emplace(id, Capture(world, world.entity(replica.entity), replica.had));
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
	const auto first = prefab ? TakeEntity(world, body, PartTypes(world), session.encoding) : std::nullopt;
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

std::optional<std::string> ReceiveBind(const flecs::world& world, std::span<const std::byte> body) {
	Session& session = SessionOf(world);
	const auto anchor = TakeUint32(body);
	auto path = anchor ? TakeString(body) : std::nullopt;
	const auto first = path ? TakeEntity(world, body, PartTypes(world), session.encoding) : std::nullopt;
	if (!first || !body.empty()) {
		return "a bind from the Server doesn't decode";
	}
	ClientReplication& client = session.replicas;
	const auto above = static_cast<NetworkId>(*anchor);
	client.known.insert(first->id);
	client.bound.insert(first->id);
	std::optional<std::uint32_t> level;
	if (above == NetworkId::None || client.boundInLevel.contains(above)) {
		client.boundInLevel.insert(first->id);
		level = client.levelNumber;
	}
	Parts parts;
	ApplyParts(parts, first->parts);
	QueueAction(
		world,
		[id = first->id, above, path = std::move(*path), parts = std::move(parts), level](
			const flecs::world& real,
			flecs::world& stage
		) { Bind(real, stage, id, above, path, parts, level); }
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
		auto change = TakeEntity(world, body, PartTypes(world), session.encoding);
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

void UnbindLevel(const flecs::world& world, const flecs::world& stage, const std::uint32_t levelNumber) {
	ClientReplication& client = SessionOf(world).replicas;
	client.levelNumber = levelNumber;
	for (const NetworkId id : std::exchange(client.boundInLevel, {})) {
		const auto found = client.entities.find(id);
		if (found != client.entities.end() && world.is_alive(found->second)) {
			stage.entity(found->second).remove<NetworkIdentity>();
		}
		client.entities.erase(id);
		client.known.erase(id);
		client.bound.erase(id);
		client.shown.erase(id);
		client.received.erase(id);
	}
}

void ForgetReplicas(const flecs::world& world) {
	Session& session = SessionOf(world);
	const ClientReplication client = std::exchange(session.replicas, {});
	for (const auto& [id, entity] : client.entities) {
		if (!client.bound.contains(id) && world.is_alive(entity)) {
			world.entity(entity).destruct();
		}
	}
	world.remove_all<NetworkIdentity>();
	session.authority.replicas.clear();
	session.authority.ids.clear();
	session.authority.tooLarge.clear();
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
		entity = found == session.authority.replicas.end() || found->second.gone ? 0 : found->second.entity;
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
