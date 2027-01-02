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
#include "ordered.hpp"
#include "session_state.hpp"

namespace engine::networking {

namespace {

// On an entity that was refused replication, so it is reported once.
struct ReplicationRefused {};

constexpr std::size_t kStateHeader = 1 + 4 * sizeof(std::uint32_t);
// The most of one send taken by entities the Baseline lacks: those just spawned, or, once a Client has confirmed
// nothing for a history of sends, every one. The rest follow as sends are confirmed. Without a limit, a Client whose
// link had stalled would be sent everything in each send from then on, more than a slow link carries, and would never
// receive all of one to confirm it.
constexpr std::size_t kNewEntityBytesPerSend = 8 * 1024;
// How often a Client repeats a report that says nothing new.
constexpr std::chrono::milliseconds kReportAgain{100};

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

// How each Client will come by a newly replicated entity, or nothing while it waits for one above it that brings it to
// be replicated again. The error says why no Client can.
std::expected<std::optional<ServerReplication::Replica>, std::string>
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
			// Disabled or untagged.
			const bool returns =
				(above.has<Replicated>() && !above.has<ReplicationRefused>()) || server.released.contains(above.id());
			const auto path = returns ? NamePath(entity, above.id()) : std::nullopt;
			if (path && BroughtBy(above, *path)) {
				return std::nullopt;
			}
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

// ── a Server's replicas ──────────────────────────────────────────────────────

// Forgets everything of one replica. Its entity is the caller's business.
void Erase(Session& session, const NetworkId id) {
	ServerReplication& server = session.authority;
	const auto found = server.replicas.find(id);
	if (found == server.replicas.end()) {
		return;
	}
	const ServerReplication::Replica& replica = found->second;
	const auto named = server.named.find({replica.anchor, replica.path});
	if (named != server.named.end() && named->second == id) {
		server.named.erase(named);
	}
	const auto current = server.ids.find(replica.entity);
	if (current != server.ids.end() && current->second == id) {
		server.ids.erase(current);
	}
	server.tooLarge.erase(
		server.tooLarge.lower_bound({id, 0}),
		server.tooLarge.lower_bound({static_cast<NetworkId>(static_cast<std::uint32_t>(id) + 1), 0})
	);
	for (auto& [connection, peer] : session.peers) {
		peer.replication.spawned.erase(id);
		peer.replication.unheard.erase(id);
	}
	server.replicas.erase(found);
}

void Add(Session& session, const NetworkId id, ServerReplication::Replica replica) {
	ServerReplication& server = session.authority;
	if (!replica.path.empty()) {
		const auto at = server.named.find({replica.anchor, replica.path});
		if (at != server.named.end()) {
			// What takes a name means the one that had it no longer counts as destroyed: a Client keeps its entity.
			ServerReplication::Replica& old = server.replicas.at(at->second);
			if (old.gone) {
				Erase(session, at->second);
			}
			else {
				old.replaced = true;
			}
		}
		server.named.insert_or_assign({replica.anchor, replica.path}, id);
	}
	server.replicas[id] = std::move(replica);
}

// Forgets that a Client was to have `id` and what is anchored to it, none of which it will be sent.
void Unspawn(const ServerReplication& server, Peer& peer, const NetworkId id) {
	peer.replication.spawned.erase(id);
	peer.replication.unheard.erase(id);
	// An anchor has the lower id.
	for (auto at = server.replicas.upper_bound(id); at != server.replicas.end(); ++at) {
		if (at->second.anchor == id && peer.replication.spawned.contains(at->first)) {
			peer.reliable.Drop(at->first);
			Unspawn(server, peer, at->first);
		}
	}
}

// The replicas bound by a path under `anchor` that starts with `prefix`, that are destroyed.
void GoneUnder(const ServerReplication& server, const NetworkId anchor, const std::string& prefix, auto&& found) {
	for (auto at = server.named.lower_bound({anchor, prefix}); at != server.named.end(); ++at) {
		const auto& [key, id] = *at;
		if (key.first != anchor || !key.second.starts_with(prefix)) {
			return;
		}
		if (server.replicas.at(id).gone) {
			found(id, key.second);
		}
	}
}

// Forgets the destroyed replicas that need no word of their own any more: those anchored to one that has just gone
// (`dropped`, forgotten, and `destroyed`, kept as destroyed), and those beside and under one just destroyed.
void EraseCovered(Session& session, const std::vector<NetworkId>& dropped, const std::vector<NetworkId>& destroyed) {
	const ServerReplication& server = session.authority;
	std::set<NetworkId> covered;
	const auto cover = [&covered](const NetworkId id, const std::string&) { covered.insert(id); };
	for (const std::vector<NetworkId>* went : {&dropped, &destroyed}) {
		for (const NetworkId anchor : *went) {
			GoneUnder(server, anchor, {}, cover);
		}
	}
	for (const NetworkId id : destroyed) {
		const ServerReplication::Replica& replica = server.replicas.at(id);
		GoneUnder(server, replica.anchor, replica.path + "::", cover);
		for (std::size_t end = replica.path.rfind("::"); end != std::string::npos && end > 0;
			 end = replica.path.rfind("::", end - 1)) {
			const auto above = server.named.find({replica.anchor, replica.path.substr(0, end)});
			if (above != server.named.end() && server.replicas.at(above->second).gone) {
				covered.insert(id);
				break;
			}
		}
	}
	for (const NetworkId id : covered) {
		Erase(session, id);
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
		// Often one the Server destroyed and made again: it can't be made here.
		if (client.unbound.emplace(anchor, path).second) {
			ecs::Log(world).warn("[Replication] There is no '{}' here to bind, so it is ignored", path);
		}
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

// Lets go of an id, and with `destroy` of the entity too.
void Forget(const flecs::world& world, flecs::world& stage, const NetworkId id, const bool destroy) {
	ClientReplication& client = SessionOf(world).replicas;
	const auto found = client.entities.find(id);
	if (found != client.entities.end() && world.is_alive(found->second)) {
		const auto* identity = world.entity(found->second).try_get<NetworkIdentity>();
		if (destroy) {
			stage.entity(found->second).destruct();
		}
		// A successor may have been bound to it already.
		else if (identity != nullptr && identity->id == id) {
			stage.entity(found->second).remove<NetworkIdentity>();
		}
	}
	client.entities.erase(id);
	client.bound.erase(id);
	client.boundInLevel.erase(id);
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

// Every Message of the send of `tick` has arrived, and has been applied. Confirms it if all of it could be.
void CompleteSend(ClientReplication& client, const std::uint32_t tick) {
	const ClientReplication::Assembly send = std::move(client.assemblies.at(tick));
	// One still open from before it would be confirmed too late to count.
	client.assemblies.erase(client.assemblies.begin(), client.assemblies.upper_bound(tick));
	LatestState state;
	if (send.baseline != 0) {
		const auto base = std::ranges::find(client.history, send.baseline, &SentState::tick);
		if (base == client.history.end()) {
			return; // not confirmed, so the Server moves on to a Full Sync
		}
		state = *base->state;
		std::erase_if(state, [&client](const auto& entry) { return !client.known.contains(entry.first); });
	}
	for (const auto& [index, changes] : send.parts) {
		for (const EntityChange& change : changes) {
			// One not spawned yet, or gone. A later send covers it, as this one is never a Baseline.
			if (!client.known.contains(change.id)) {
				return;
			}
			ApplyParts(state[change.id], change.parts);
		}
	}
	// The Server's Baseline only moves forward, and is at most a history of sends behind.
	std::erase_if(client.history, [&send](const SentState& sent) { return sent.tick < send.baseline; });
	client.history.push_back({.tick = tick, .state = std::make_shared<const LatestState>(std::move(state))});
	while (client.history.size() > kSendHistory + 1) {
		client.history.pop_front();
	}
	client.wholeTick = tick;
	client.toConfirm = tick;
}

// ── a Server ─────────────────────────────────────────────────────────────────

// Reused for every entity of every Client, so that encoding one allocates nothing.
struct Encoder {
	const std::vector<PartType>& types;
	std::vector<const Part*> changes;
	std::vector<std::byte> bytes;
	std::vector<const Parts*> since; // one entity's states in the sends since the Baseline
};

// Encodes into `encoder.bytes` what of one entity goes to a Client that has `before` (DiffParts), leaving it empty when
// nothing does. Components that don't fit `space` bytes are left out, the largest first, and `trimmed` then holds the
// parts without them. False when even that doesn't fit.
bool EncodeFitting(
	const flecs::world& world,
	Session& session,
	Encoder& encoder,
	const NetworkId id,
	const Parts& parts,
	const Parts* before,
	const std::size_t space,
	std::optional<Parts>& trimmed
) {
	std::vector<const Part*>& changes = encoder.changes;
	DiffParts(parts, before, encoder.since, changes);
	encoder.bytes.clear();
	while (!changes.empty()) {
		encoder.bytes.clear();
		AppendEntity(world, encoder.bytes, encoder.types, session.encoding, id, changes);
		if (encoder.bytes.size() <= space) {
			return true;
		}
		const auto weight = [](const Part* part) {
			return part->type < kFirstComponentPart || part->removed ? std::size_t{0} : part->bytes.size() + 1;
		};
		const auto largest = std::ranges::max_element(changes, {}, weight);
		if (weight(*largest) == 0) {
			ecs::Log(world).error(
				"[Replication] Entity {} needs {} bytes, more than one unreliable Message carries; its state isn't "
				"sent",
				static_cast<std::uint32_t>(id),
				encoder.bytes.size()
			);
			return false;
		}
		const PartId type = (*largest)->type;
		if (session.authority.tooLarge.emplace(id, type).second) {
			const auto& replica = session.authority.replicas.at(id);
			ecs::Log(world).error(
				"[Replication] {} on '{}' doesn't fit: the entity's state needs {} bytes and one unreliable Message "
				"carries {}. The component is left out; register it as Delivery::Ordered to send it whole",
				encoder.types[type].name,
				world.entity(replica.entity).path().c_str(),
				encoder.bytes.size(),
				space
			);
		}
		changes.erase(largest);
		encoder.bytes.clear();
		if (!trimmed) {
			trimmed = parts;
		}
		std::erase_if(*trimmed, [type](const Part& part) { return part.type == type; });
	}
	return true;
}

// The Latest state messages of one send to one Client, as what differs from the send of `baseline`, which `history`
// holds with those made since. What is too large for a message is left out, of `state` too.
std::vector<std::vector<std::byte>> PackState(
	const flecs::world& world,
	Session& session,
	const std::uint32_t tick,
	const std::deque<SentState>& history,
	const SentState* baseline,
	std::shared_ptr<const LatestState>& state,
	PeerReplication& replication,
	const bool syncing,
	const std::size_t largest
) {
	std::vector<std::vector<std::byte>> bodies(1);
	std::vector<NetworkId> leftOut;
	std::vector<std::pair<NetworkId, Parts>> trimmedParts;
	Encoder encoder{.types = PartTypes(world)};
	std::size_t newBytes = 0;
	// New entities take the send's budget from where the last one ran out of it, and round again: starting from the
	// lowest id each time, those far from it would have no turn while no send is confirmed.
	const auto from = state->lower_bound(replication.nextNew);
	std::optional<NetworkId> ranOut;
	// Where each send since the Baseline has got to: all are in NetworkId order, as `state` is.
	std::vector<std::pair<LatestState::const_iterator, LatestState::const_iterator>> since;
	for (const auto& [first, last] : {std::pair{from, state->end()}, std::pair{state->begin(), from}}) {
		if (first == last) {
			continue;
		}
		since.clear();
		for (const SentState& sent : history) {
			if (baseline != nullptr && sent.tick > baseline->tick) {
				since.emplace_back(sent.state->lower_bound(first->first), sent.state->end());
			}
		}
		for (auto entity = first; entity != last; ++entity) {
			const auto& [id, parts] = *entity;
			// While a queue still waits, an entity goes in a send only once the Client has reported its Spawn: one it
			// didn't know would keep it from confirming any send of the whole sync.
			if (!replication.spawned.contains(id) || (syncing && replication.unheard.contains(id))) {
				leftOut.push_back(id);
				continue;
			}
			const Parts* before = nullptr;
			if (baseline != nullptr) {
				const auto found = baseline->state->find(id);
				before = found == baseline->state->end() ? nullptr : &found->second;
			}
			if (before == nullptr && newBytes >= kNewEntityBytesPerSend) {
				if (!ranOut) {
					ranOut = id;
				}
				leftOut.push_back(id);
				continue;
			}
			encoder.since.clear();
			for (auto& [at, end] : since) {
				while (at != end && at->first < id) {
					++at;
				}
				if (at != end && at->first == id) {
					encoder.since.push_back(&at->second);
				}
			}
			std::optional<Parts> trimmed;
			if (!EncodeFitting(world, session, encoder, id, parts, before, largest - kStateHeader, trimmed)) {
				leftOut.push_back(id);
				continue;
			}
			if (trimmed) {
				trimmedParts.emplace_back(id, std::move(*trimmed));
			}
			if (before == nullptr) {
				newBytes += encoder.bytes.size();
			}
			if (kStateHeader + bodies.back().size() + encoder.bytes.size() > largest) {
				bodies.emplace_back();
			}
			bodies.back().insert(bodies.back().end(), encoder.bytes.begin(), encoder.bytes.end());
		}
	}
	if (ranOut) {
		replication.nextNew = *ranOut;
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
	const std::vector<std::vector<std::byte>> messages = PackState(
		world,
		SessionOf(world),
		tick,
		replication.history,
		baseline,
		state,
		replication,
		!peer.reliable.Empty(),
		largest
	);
	// With nothing to tell, the Client already shows this: a value it may have been shown and that is since changed back
	// counts as something to tell.
	const bool nothing = messages.size() == 1 && messages.front().size() == kStateHeader;
	if (nothing && (baseline != nullptr || state->empty())) {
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
	Session& session = SessionOf(world);
	ServerReplication& server = session.authority;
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
		auto described = Describe(world, server, entity);
		if (!described) {
			ecs::Log(world)
				.error("[Replication] '{}' ({}) is Replicated but {}", entity.path().c_str(), id, described.error());
			entity.add<ReplicationRefused>();
			continue;
		}
		if (!*described) {
			continue;
		}
		ServerReplication::Replica replica = std::move(**described);
		std::vector<std::string> destroyed;
		if (auto kept = server.released.extract(id)) {
			replica.had.merge(kept.mapped().had);
			destroyed = std::move(kept.mapped().gone);
		}
		const auto network = static_cast<NetworkId>(++server.lastId);
		const bool level = replica.level;
		Add(session, network, std::move(replica));
		server.ids[id] = network;
		// What was destroyed under it still is, on the instance a Client makes anew.
		for (std::string& path : destroyed) {
			Add(session,
				static_cast<NetworkId>(++server.lastId),
				{.path = std::move(path), .anchor = network, .level = level, .gone = true});
		}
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
	std::set<NetworkId> level;
	for (const auto& [id, replica] : session.authority.replicas) {
		if (!replica.level) {
			continue;
		}
		if (!replica.gone && world.is_alive(replica.entity)) {
			world.entity(replica.entity).remove<NetworkIdentity>();
		}
		level.insert(id);
	}
	// What waits about the Level being left is of no use to anyone.
	for (auto& [connection, peer] : session.peers) {
		peer.reliable.Drop(level);
	}
	for (const NetworkId id : level) {
		Erase(session, id);
	}
}

void SendSpawns(const flecs::world& world) {
	Session& session = SessionOf(world);
	Encoder encoder{.types = PartTypes(world)};
	for (auto& [connection, peer] : session.peers) {
		if (peer.client == 0 || !peer.levelReady) {
			continue;
		}
		const std::size_t unreliable = peer.transport->LargestMessage(connection, Lane::Unreliable);
		if (unreliable <= kStateHeader) {
			continue;
		}
		// The Level's own entities first, which a Client needs to make sense of its Level, then the rest. What is
		// anchored to another comes in the second pass, by id, behind its anchor.
		std::vector<std::pair<NetworkId, ServerReplication::Replica*>> unsent;
		for (const bool level : {true, false}) {
			for (auto& [id, replica] : session.authority.replicas) {
				if ((replica.level && replica.anchor == NetworkId::None) == level
					&& !peer.replication.spawned.contains(id)) {
					unsent.emplace_back(id, &replica);
				}
			}
		}
		for (const auto& [id, found] : unsent) {
			ServerReplication::Replica& replica = *found;
			const bool alive = !replica.gone && world.is_alive(replica.entity);
			if (!alive && !replica.gone) {
				continue;
			}
			// While this Client isn't counted among those that have it.
			UpdateOrdered(world, session, id, replica);
			peer.replication.spawned.insert(id);
			peer.replication.unheard.insert(id);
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
			if (EncodeFitting(world, session, encoder, id, parts, nullptr, unreliable - kStateHeader, trimmed)
				&& !encoder.bytes.empty()) {
				frame.insert(frame.end(), encoder.bytes.begin(), encoder.bytes.end());
			}
			else {
				AppendEntity(world, frame, encoder.types, session.encoding, id, {});
			}
			QueueReliable(world, peer, connection, frame, static_cast<std::uint32_t>(id));
			QueueOrderedWhole(world, session, id, replica, peer, connection);
			if (replica.gone) {
				std::vector<std::byte> destroy = Frame(FrameKind::Destroy);
				AppendUint32(destroy, static_cast<std::uint32_t>(id));
				QueueReliable(world, peer, connection, destroy);
			}
		}
	}
}

void SendDestroys(const flecs::world& world) {
	Session& session = SessionOf(world);
	ServerReplication& server = session.authority;
	std::erase_if(server.released, [&world](const auto& entry) { return !world.is_alive(entry.first); });
	const auto tell = [&](const NetworkId id, const FrameKind kind) {
		std::vector<std::byte> frame = Frame(kind);
		AppendUint32(frame, static_cast<std::uint32_t>(id));
		for (auto& [connection, peer] : session.peers) {
			if (!peer.replication.spawned.contains(id)) {
				continue;
			}
			// A Client is told nothing of what was destroyed before its Spawn left.
			if (kind == FrameKind::Destroy && server.replicas.at(id).path.empty() && peer.reliable.Unsend(id)) {
				Unspawn(server, peer, id);
				continue;
			}
			QueueReliable(world, peer, connection, frame);
		}
	};
	std::vector<NetworkId> over;      // to be forgotten
	std::vector<NetworkId> destroyed; // to be remembered as destroyed, for later joiners
	std::set<NetworkId> released;     // dropped while alive, and what is anchored to them goes with them
	// In id order, so an anchor comes before what is anchored to it.
	for (auto& [id, replica] : server.replicas) {
		if (replica.gone) {
			continue;
		}
		const bool alive = world.is_alive(replica.entity);
		const flecs::entity entity = world.entity(replica.entity);
		if (alive && entity.has<Replicated>() && !entity.has(flecs::Disabled) && !released.contains(replica.anchor)) {
			continue;
		}
		server.ids.erase(replica.entity);
		// One a Client had before is destroyed there only if it is destroyed here and nothing has taken its name. One
		// it spawned is destroyed whatever has become of it here.
		if (alive) {
			entity.remove<NetworkIdentity>();
			released.insert(id);
			ServerReplication::Released& kept = server.released[replica.entity];
			kept.had = replica.had;
			tell(id, replica.path.empty() ? FrameKind::Destroy : FrameKind::Release);
			over.push_back(id);
		}
		else if (replica.path.empty()) {
			tell(id, FrameKind::Destroy);
			over.push_back(id);
		}
		else if (replica.replaced) {
			tell(id, FrameKind::Release);
			over.push_back(id);
		}
		else {
			replica.gone = true;
			tell(id, FrameKind::Destroy);
			destroyed.push_back(id);
		}
	}
	// Before they are erased with their anchors.
	for (const NetworkId id : released) {
		std::vector<std::string>& gone = server.released[server.replicas.at(id).entity].gone;
		GoneUnder(server, id, {}, [&gone](const NetworkId, const std::string& path) { gone.push_back(path); });
	}
	for (const NetworkId id : over) {
		Erase(session, id);
	}
	EraseCovered(session, over, destroyed);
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

std::optional<std::string>
ReceiveConfirm(Peer& peer, std::span<const std::byte> body, const std::chrono::microseconds now) {
	const auto tick = TakeUint32(body);
	const auto received = TakeUint32(body);
	if (!received || !body.empty()) {
		return "its confirmation doesn't decode";
	}
	const auto arrived = peer.reliable.Report(*received, now);
	if (!arrived) {
		return "it reported receiving more than it was sent";
	}
	PeerReplication& replication = peer.replication;
	for (const NetworkId id : *arrived) {
		replication.unheard.erase(id);
	}
	if (*tick > replication.confirmed && std::ranges::contains(replication.history, *tick, &SentState::tick)) {
		replication.confirmed = *tick;
		std::erase_if(replication.history, [&](const SentState& sent) { return sent.tick < *tick; });
	}
	return std::nullopt;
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

namespace {

bool ReceiveForget(const flecs::world& world, std::span<const std::byte> body, const bool destroy) {
	const auto value = TakeUint32(body);
	if (!value || !body.empty()) {
		return false;
	}
	const auto id = static_cast<NetworkId>(*value);
	ClientReplication& client = SessionOf(world).replicas;
	client.known.erase(id);
	client.received.erase(id);
	client.receivedTick.erase(id);
	client.pieces.Drop(*value);
	QueueAction(world, [id, destroy](const flecs::world& real, flecs::world& stage) {
		Forget(real, stage, id, destroy);
	});
	return true;
}

} // namespace

bool ReceiveDestroy(const flecs::world& world, const std::span<const std::byte> body) {
	return ReceiveForget(world, body, true);
}

bool ReceiveRelease(const flecs::world& world, const std::span<const std::byte> body) {
	return ReceiveForget(world, body, false);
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
	if (*tick <= client.wholeTick) {
		return true;
	}
	// Each entity as soon as it arrives, unless a newer send has brought it already. What it says is all that differs
	// from what this Client may be showing (PackState).
	for (const EntityChange& change : changes) {
		if (!client.known.contains(change.id)) {
			continue;
		}
		std::uint32_t& newest = client.receivedTick[change.id];
		if (*tick > newest) {
			newest = *tick;
			ApplyParts(client.received[change.id], change.parts);
			client.unwritten = true;
		}
	}
	ClientReplication::Assembly& send = client.assemblies[*tick];
	send.baseline = *baseline;
	send.count = *count;
	send.parts.insert_or_assign(*index, std::move(changes));
	if (send.parts.size() >= send.count) {
		CompleteSend(client, *tick);
	}
	else if (client.assemblies.size() > kOpenSends) {
		client.assemblies.erase(client.assemblies.begin());
	}
	return true;
}

void SendConfirm(const flecs::world& world) {
	Session& session = SessionOf(world);
	const std::uint32_t tick = std::exchange(session.replicas.toConfirm, 0);
	if (!session.server || !session.server->joined) {
		return;
	}
	ServerLink& link = *session.server;
	const std::chrono::microseconds now = world.get<NetworkClock>().now();
	if (tick == 0 && link.received == link.reported && now - link.reportedAt < kReportAgain) {
		return;
	}
	link.reported = link.received;
	link.reportedAt = now;
	std::vector<std::byte> frame = Frame(FrameKind::Confirm);
	AppendUint32(frame, tick);
	AppendUint32(frame, link.received);
	session.server->transport->Send(session.server->connection, Lane::Unreliable, frame);
}

void UnbindLevel(const flecs::world& world, const flecs::world& stage, const std::uint32_t levelNumber) {
	ClientReplication& client = SessionOf(world).replicas;
	client.levelNumber = levelNumber;
	client.unbound.clear();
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
		client.receivedTick.erase(id);
		client.pieces.Drop(static_cast<std::uint32_t>(id));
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
	session.authority.named.clear();
	session.authority.released.clear();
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
