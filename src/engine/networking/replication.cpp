#include "replication.hpp"

#include <algorithm>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "component_parts.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/fixed_step/fixed_step_components.hpp"
#include "engine/spatial/spatial_components.hpp"
#include "handshake.hpp"
#include "movement.hpp"
#include "ordered.hpp"
#include "session_state.hpp"
#include "visibility.hpp"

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

// Where Clients are to have a replica's entity, noting what they may then have it under.
Placement
PlacementOf(const ServerReplication& server, ServerReplication::Replica& replica, const flecs::entity entity) {
	const flecs::entity_t parent = entity.parent().id();
	if (parent == replica.home) {
		return {};
	}
	replica.moved = true;
	const auto found = server.ids.find(parent);
	if (parent == 0 || found == server.ids.end()) {
		return {.place = Place::World};
	}
	replica.under.insert(found->second);
	return {.place = Place::Child, .parent = found->second};
}

Parts CapturePlace(const flecs::world& world, const ServerReplication& server, ServerReplication::Replica& replica) {
	const flecs::entity entity = world.entity(replica.entity);
	const Placement placement = PlacementOf(server, replica, entity);
	Parts parts;
	CaptureMovement(world, entity, placement, replica.moved, parts);
	return parts;
}

Parts Capture(const flecs::world& world, const ServerReplication& server, ServerReplication::Replica& replica) {
	Parts parts = CapturePlace(world, server, replica);
	CaptureComponents(world, server, world.entity(replica.entity), replica.had, parts);
	return parts;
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

// How Clients came by an entity dropped while alive, which is how they are to again, however it has been moved since: one
// that was spawned isn't taken for a child of what it is under now. Nothing for an entity Describe is to look at. Else as
// Describe answers.
std::optional<std::expected<std::optional<ServerReplication::Replica>, std::string>>
BoundAsBefore(const flecs::world& world, const ServerReplication& server, const flecs::entity entity) {
	const auto kept = server.released.find(entity.id());
	if (kept == server.released.end()) {
		return std::nullopt;
	}
	const ServerReplication::Released& was = kept->second;
	ServerReplication::Replica replica{.entity = entity.id(), .path = was.path, .home = was.home};
	NoteOwned(world, entity, replica.had);
	if (!was.prefab.empty()) {
		replica.prefab = was.prefab;
		for (int32_t i = 0; const flecs::entity base = entity.target(flecs::IsA, i); ++i) {
			NoteGivenBy(world, base, replica.had);
		}
		return replica;
	}
	if (was.anchor == 0) {
		replica.level = entity.has<ecs::LevelEntity>();
		if (!replica.level) {
			return std::nullopt;
		}
		return replica;
	}
	const NetworkId anchor = ServerIdOf(world, server, was.anchor);
	if (anchor == NetworkId::None) {
		// It waits for what brought it.
		if (world.is_alive(was.anchor)) {
			return std::optional<ServerReplication::Replica>{};
		}
		return std::unexpected{std::string{"was brought by an instance that has gone, so no Client can make it again"}};
	}
	replica.anchor = anchor;
	replica.level = server.replicas.at(anchor).level;
	return replica;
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
		replica.home = entity.parent().id();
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
			replica.home = entity.parent().id();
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

// A Client destroys what is under an entity it destroys, and its newest state, which is unreliable, may not have moved
// what has since left. So before the Clients are told that the entities of `going` are destroyed, or that their Level is,
// `queue` is given what to send each, reliably and so in order, of each survivor it may have under one of them: where it
// is now.
void SendDetaches(
	const flecs::world& world,
	Session& session,
	const std::set<NetworkId>& going,
	const std::set<NetworkId>& told,
	const std::function<void(Peer&, ConnectionId, const std::shared_ptr<const std::vector<std::byte>>&, std::uint32_t)>&
		queue
) {
	if (going.empty() || !ecs::HasSingleton<fixed_step::FixedStepState>(world)) {
		return;
	}
	const auto tick = static_cast<std::uint32_t>(world.get<fixed_step::FixedStepState>().tick);
	const std::vector<PartType>& types = PartTypes(world);
	for (auto& [id, replica] : session.authority.replicas) {
		if (replica.gone
			|| told.contains(id)
			|| !world.is_alive(replica.entity)
			|| std::erase_if(replica.under, [&going](const NetworkId above) { return going.contains(above); }) == 0) {
			continue;
		}
		std::vector<std::byte> frame = Frame(FrameKind::Detach);
		AppendUint32(frame, tick);
		const Parts parts = CapturePlace(world, session.authority, replica);
		std::vector<const Part*> all;
		for (const Part& part : parts) {
			all.push_back(&part);
		}
		AppendEntity(world, frame, types, session.encoding, id, all);
		const auto shared = std::make_shared<const std::vector<std::byte>>(std::move(frame));
		const std::optional<Placement> placement = PlacementIn(parts);
		for (auto& [connection, peer] : session.peers) {
			// A parent hidden from it isn't named to it: what is under that is hidden too, and about to be taken.
			if (peer.replication.spawned.contains(id)
				&& !(placement && peer.replication.hidden.contains(placement->parent))) {
				queue(peer, connection, shared, static_cast<std::uint32_t>(id));
				peer.replication.detached[id] = tick;
			}
		}
	}
}

// A Client destroys what is under an entity of the Level as it destroys that. What it has there without a Network Id is
// hidden from it, or not replicated just now, and may have left: before the Destroy of `destroyed` it is to set down
// those still here, below that one's path or brought by it. Only the anchor and path go, which its own Level file has:
// nothing of what or where the entity is now. One it has by an id is seen to by SendDetaches.
void QueueKeeps(
	const flecs::world& world,
	const ServerReplication& server,
	Peer& peer,
	const ConnectionId connection,
	const NetworkId destroyed
) {
	const ServerReplication::Replica& replica = server.replicas.at(destroyed);
	if (!replica.level) {
		return;
	}
	const auto keep = [&](const NetworkId anchor, const std::string& path) {
		std::vector<std::byte> frame = Frame(FrameKind::Keep);
		AppendUint32(frame, static_cast<std::uint32_t>(anchor));
		AppendString(frame, path);
		QueueReliable(world, peer, connection, frame);
	};
	const std::string below = replica.path + "::";
	// Those under its path from the same anchor, then those it brought.
	for (const auto& [anchor, prefix] : {std::pair{replica.anchor, below}, std::pair{destroyed, std::string{}}}) {
		for (auto at = server.named.lower_bound({anchor, prefix});
			 at != server.named.end() && at->first.first == anchor && at->first.second.starts_with(prefix);
			 ++at) {
			const ServerReplication::Replica& other = server.replicas.at(at->second);
			if (!other.gone && world.is_alive(other.entity) && !peer.replication.spawned.contains(at->second)) {
				keep(anchor, at->first.second);
			}
		}
	}
	// Those the Server has stopped replicating, which have no id.
	const auto anchoredAt = server.replicas.find(replica.anchor);
	const flecs::entity_t anchor = anchoredAt == server.replicas.end() ? 0 : anchoredAt->second.entity;
	for (const auto& [entity, was] : server.released) {
		if (!was.prefab.empty() || was.path.empty() || !world.is_alive(entity)) {
			continue;
		}
		if (was.anchor == anchor && was.path.starts_with(below)) {
			keep(replica.anchor, was.path);
		}
		else if (was.anchor != 0 && was.anchor == replica.entity) {
			keep(destroyed, was.path);
		}
	}
}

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
		peer.replication.detached.erase(id);
		peer.replication.hidden.erase(id);
		peer.replication.owned.erase(id);
		peer.replication.hiddenAt.erase(id);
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

bool HiddenFromAny(const Session& session, const NetworkId id) {
	return std::ranges::any_of(session.peers, [id](const auto& entry) {
		return entry.second.replication.hidden.contains(id);
	});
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

// Whether an entity that is still here was brought by the instance of `id`, which Clients that join later are then sent
// to get it from, although it has since been destroyed.
bool LeftBehind(const flecs::world& world, const ServerReplication& server, const NetworkId id) {
	// An anchor has the lower id.
	for (auto at = server.replicas.upper_bound(id); at != server.replicas.end(); ++at) {
		if (at->second.anchor == id
			&& ((!at->second.gone && world.is_alive(at->second.entity)) || LeftBehind(world, server, at->first))) {
			return true;
		}
	}
	return false;
}

// What `replication` hasn't been sent, in the order to send it: the Level's own entities first, which a Client needs to
// make sense of its Level, then the rest, but each anchor before what is bound from it, and each parent before its child
// where that leaves it so: an instance moved under what it brought goes first, and waits on the Client for its parent.
std::vector<std::pair<NetworkId, ServerReplication::Replica*>>
SpawnOrder(const flecs::world& world, ServerReplication& server, const PeerReplication& replication) {
	std::vector<std::pair<NetworkId, ServerReplication::Replica*>> order;
	std::set<NetworkId> seen;
	std::set<NetworkId> adding;
	// Whether `id` can't be bound until one now being added has been.
	const auto waits = [&server, &adding](NetworkId id) {
		for (auto found = server.replicas.find(id); found != server.replicas.end(); found = server.replicas.find(id)) {
			id = found->second.anchor;
			if (adding.contains(id)) {
				return true;
			}
		}
		return false;
	};
	const std::function<void(NetworkId)> add = [&](const NetworkId id) {
		const auto found = server.replicas.find(id);
		if (found == server.replicas.end()
			|| replication.spawned.contains(id)
			|| replication.hidden.contains(id)
			|| !seen.insert(id).second) {
			return;
		}
		ServerReplication::Replica& replica = found->second;
		adding.insert(id);
		if (replica.anchor != NetworkId::None) {
			add(replica.anchor);
		}
		if (!replica.gone && world.is_alive(replica.entity)) {
			const NetworkId parent = ServerIdOf(world, server, world.entity(replica.entity).parent().id());
			if (!waits(parent)) {
				add(parent);
			}
		}
		adding.erase(id);
		order.emplace_back(id, &replica);
	};
	for (const bool level : {true, false}) {
		for (const auto& [id, replica] : server.replicas) {
			if ((replica.level && replica.anchor == NetworkId::None) == level) {
				add(id);
			}
		}
	}
	return order;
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
void EraseCovered(
	const flecs::world& world,
	Session& session,
	const std::vector<NetworkId>& dropped,
	const std::vector<NetworkId>& destroyed
) {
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
		// One that brought what is still here stays, as a Client needs it to bind that.
		if (!LeftBehind(world, server, id)) {
			Erase(session, id);
		}
	}
}

// ── what one Client may see ──────────────────────────────────────────────────

// Drops what waits for a Client about `id` that its sends haven't reached yet.
void Purge(Session& session, const ConnectionId connection, const NetworkId id, const std::uint32_t part) {
	std::erase_if(session.outbox, [&](const Outgoing& outgoing) {
		return outgoing.connection == connection
			   && outgoing.about == static_cast<std::uint32_t>(id)
			   && (part == 0 || outgoing.part == part);
	});
}

// Takes from a Client what it had of the entities now hidden from it: one the Server spawned is destroyed there, and one
// of the Level is released, and stays as last received but for what was only its owner's.
void Hide(
	const flecs::world& world,
	Session& session,
	Peer& peer,
	const ConnectionId connection,
	const std::vector<NetworkId>& ids,
	const std::uint32_t tick
) {
	PeerReplication& replication = peer.replication;
	std::vector<NetworkId> had;
	std::set<NetworkId> destroying;
	for (const NetworkId id : ids) {
		if (replication.spawned.contains(id)) {
			had.push_back(id);
			if (!session.authority.replicas.at(id).level) {
				destroying.insert(id);
			}
		}
	}
	if (had.empty()) {
		return;
	}
	// The releases first, as a Client releasing one moves out from under it what is then destroyed.
	std::ranges::stable_partition(had, [&destroying](const NetworkId id) { return !destroying.contains(id); });
	for (const NetworkId id : had) {
		const ServerReplication::Replica& replica = session.authority.replicas.at(id);
		const bool destroy = destroying.contains(id);
		auto given = replication.given.lower_bound({replica.entity, 0});
		while (given != replication.given.end() && given->first == replica.entity) {
			if (!destroy) {
				// About nothing, so that dropping what waits about the entity later leaves it.
				QueueReliable(world, peer, connection, RemovedFrame(id, given->second));
			}
			given = replication.given.erase(given);
		}
		Purge(session, connection, id, 0);
		// One whose Spawn hasn't left is never heard of.
		if (!peer.reliable.Unsend(id)) {
			peer.reliable.Drop(id);
			std::vector<std::byte> frame = Frame(destroy ? FrameKind::Destroy : FrameKind::Release);
			AppendUint32(frame, static_cast<std::uint32_t>(id));
			QueueReliable(world, peer, connection, frame);
		}
		replication.spawned.erase(id);
		replication.unheard.erase(id);
		// To this Client it is new when shown again: what was sent before says nothing of what it then holds.
		replication.detached[id] = tick;
		replication.hiddenAt[id] = tick;
	}
}

// Takes back the Ordered components that were only the owner's, and sends a new owner all of them. Latest ones follow
// with the state (PartsFor).
void ChangeOwner(
	const flecs::world& world,
	Session& session,
	Peer& peer,
	const ConnectionId connection,
	const std::set<NetworkId>& was
) {
	PeerReplication& replication = peer.replication;
	const std::vector<PartId>& ordered = OrderedParts(world);
	for (const NetworkId id : was) {
		if (replication.owned.contains(id) || !replication.spawned.contains(id)) {
			continue;
		}
		const ServerReplication::Replica& replica = session.authority.replicas.at(id);
		for (const PartId part : ordered) {
			if (!MarkedAt(world, part).ownerOnly) {
				continue;
			}
			Purge(session, connection, id, part);
			peer.reliable.DropChanges(id, part);
			if (replication.given.erase({replica.entity, part}) != 0) {
				session.outbox.push_back({
					.transport = peer.transport,
					.connection = connection,
					.frame = RemovedFrame(id, part),
				});
			}
		}
	}
	for (const NetworkId id : replication.owned) {
		if (was.contains(id) || !replication.spawned.contains(id)) {
			continue;
		}
		ServerReplication::Replica& replica = session.authority.replicas.at(id);
		UpdateOrdered(world, session, id, replica);
		for (const PartId part : ordered) {
			if (MarkedAt(world, part).ownerOnly) {
				// All of it stands for any change still waiting.
				Purge(session, connection, id, part);
				ResendOrdered(world, session, id, replica, part, peer, connection);
			}
		}
	}
}

// ── a Remote Client ──────────────────────────────────────────────────────────

// ── where a Remote Client has each entity ────────────────────────────────────

// `entity` or one above it.
bool IsUnder(flecs::entity entity, const flecs::entity_t above) {
	for (; entity; entity = entity.parent()) {
		if (entity.id() == above) {
			return true;
		}
	}
	return false;
}

flecs::entity_t HomeOf(const flecs::world& world, const ClientReplication& client, const NetworkId id) {
	const auto found = client.homes.find(id);
	return found != client.homes.end() && world.is_alive(found->second) ? found->second : 0;
}

// Whether what the Server says of the parents leads from `id` back to `id`: no honest one does, while two entities that
// changed places may seem to until both are here. So each step must be as new as the word on `id`: of the same send, or
// standing because a send as new as that has arrived whole.
bool SaidCycle(const flecs::world& world, const ClientReplication& client, const NetworkId id) {
	const auto tickOf = [&client](const NetworkId of) {
		const auto found = client.receivedTick.find(of);
		return found == client.receivedTick.end() ? 0 : found->second;
	};
	std::set<NetworkId> seen;
	for (NetworkId at = id; seen.insert(at).second;) {
		const auto state = client.received.find(at);
		const auto placement = state == client.received.end() ? std::nullopt : PlacementIn(state->second);
		NetworkId next = NetworkId::None;
		if (placement
			&& placement->place == Place::Child
			&& (tickOf(at) == tickOf(id) || client.wholeTick >= tickOf(id))) {
			next = placement->parent;
		}
		else if (!placement || placement->place == Place::Home) {
			next = IdOf(world, HomeOf(world, client, at));
		}
		if (next == id) {
			return true;
		}
		if (next == NetworkId::None) {
			break;
		}
		at = next;
	}
	return false;
}

// Puts the entity of `id` under the parent `movement` names and writes its movement there. `changed` is what of it
// differs from what was written last. False when that parent isn't here: the entity then stays where it was last shown,
// out from under the parent it had, which may be about to go.
bool PlaceEntity(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	const NetworkId id,
	const flecs::entity_t entity,
	const Parts& movement,
	const Parts& changed
) {
	const std::optional<Placement> placement = PlacementIn(movement);
	if (!placement) {
		WriteMovement(world, stage, entity, changed);
		return true;
	}
	const auto last = client.placed.find(id);
	const bool moves = *placement != (last == client.placed.end() ? Placement{} : last->second);
	if (moves) {
		stage.merge(); // what it goes under may have been written a moment ago
		flecs::entity_t target = 0;
		bool missing = false;
		if (placement->place == Place::Home) {
			target = HomeOf(world, client, id);
		}
		else if (placement->place == Place::Child) {
			const auto found = client.entities.find(placement->parent);
			missing = found == client.entities.end() || !world.is_alive(found->second);
			target = missing ? 0 : found->second;
		}
		if (target != 0 && IsUnder(world.entity(target), entity)) {
			missing = true;
			if (SaidCycle(world, client, id) && client.cycles.insert(id).second) {
				ecs::Log(world).warn(
					"[Replication] The Server puts entity {} under itself, which is ignored",
					static_cast<std::uint32_t>(id)
				);
			}
		}
		if (missing) {
			if (world.entity(entity).parent()) {
				ReparentInPlace(world, stage, entity, 0, client.names);
				stage.merge();
				client.placed[id] = {.place = Place::World};
				client.attached.erase(id);
			}
			return false;
		}
		SetParent(world, stage, entity, target, client.names);
		stage.merge();
		client.placed[id] = *placement;
	}
	const flecs::entity parent = world.entity(entity).parent();
	// One that has never been moved takes only what changed, as one simulated here may have drifted from the rest.
	const bool whole = parent || client.placed.contains(id);
	if (whole) {
		stage.merge();
	}
	WriteMovement(world, stage, entity, whole ? movement : changed);
	if (whole) {
		stage.merge();
	}
	if (parent && IdOf(world, parent) != NetworkId::None) {
		client.attached.insert(id);
	}
	else {
		client.attached.erase(id);
	}
	return true;
}

Parts MovementOf(const Parts& parts) {
	Parts movement;
	std::ranges::copy_if(parts, std::back_inserter(movement), [](const Part& part) {
		return part.type < kFirstComponentPart;
	});
	return movement;
}

// Back under the parent it was bound under, where it is in the world, for an entity that stays when what the Server has
// said of it no longer holds.
void SendHome(const flecs::world& world, flecs::world& stage, ClientReplication& client, const NetworkId id) {
	const auto found = client.entities.find(id);
	if (client.placed.contains(id) && found != client.entities.end() && world.is_alive(found->second)) {
		const flecs::entity_t home = HomeOf(world, client, id);
		if (home == 0 || !IsUnder(world.entity(home), found->second)) {
			ReparentInPlace(world, stage, found->second, home, client.names);
			// The real world, as a world leaves its Server, has nothing queued.
			if (stage.is_stage()) {
				stage.merge();
			}
		}
	}
}

// Moves to the root, where they are in the world, what the Server has put under an entity it is letting go of. An entity
// released goes back where it was bound, to be unloaded from there, which must not take them with it. One destroyed
// takes what it brought, but not what has since been put anywhere under it: the Server says of that what becomes of it,
// and what is still to be kept may be on a Lane that hasn't arrived.
void SetDownWhatWasPutUnder(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	const NetworkId id,
	const bool destroyed
) {
	const auto found = client.entities.find(id);
	if (found == client.entities.end()
		|| !world.is_alive(found->second)
		|| ecs_count_id(world, ecs_pair(EcsChildOf, found->second)) == 0) {
		return; // nothing is under it
	}
	std::vector<std::pair<NetworkId, flecs::entity_t>> put;
	for (const auto& [other, placement] : client.placed) {
		const auto at = client.entities.find(other);
		if (other == id || at == client.entities.end() || !world.is_alive(at->second)) {
			continue;
		}
		const flecs::entity parent = world.entity(at->second).parent();
		if (parent
			&& HomeOf(world, client, other) != parent.id()
			&& (destroyed ? IsUnder(parent, found->second) : parent.id() == found->second)) {
			put.emplace_back(other, at->second);
		}
	}
	for (const auto& [other, entity] : put) {
		ReparentInPlace(world, stage, entity, 0, client.names);
		client.placed[other] = {.place = Place::World};
		client.attached.erase(other);
		// So that its movement is written again, and it goes back once there is somewhere to, as when this is shown
		// again.
		std::erase_if(client.shown[other], [](const Part& part) { return part.type < kFirstComponentPart; });
		client.unwritten = true;
	}
}

// Drops what is remembered of where `id` is and what its components name.
void ForgetLinks(ClientReplication& client, const NetworkId id) {
	client.homes.erase(id);
	client.placed.erase(id);
	client.attached.erase(id);
	client.cycles.erase(id);
	Unlink(client, id);
}

// Keeps each body that is under another replica where its parent now has it: propagation leaves a body alone.
void FollowParents(const flecs::world& world, flecs::world& stage, ClientReplication& client) {
	if (client.attached.empty() || !ecs::IsRegistered<spatial::WorldTransformOwned>(world)) {
		return;
	}
	std::vector<std::pair<int, NetworkId>> bodies;
	for (const NetworkId id : client.attached) {
		const auto found = client.entities.find(id);
		if (found != client.entities.end() && world.is_alive(found->second)) {
			const flecs::entity entity = world.entity(found->second);
			if (entity.has<spatial::WorldTransformOwned>() && entity.parent()) {
				bodies.emplace_back(Depth(entity), id);
			}
		}
	}
	std::ranges::sort(bodies); // a parent before what is under it
	for (const auto& [depth, id] : bodies) {
		ComposeUnderParent(world, stage, client.entities.at(id));
		stage.merge();
	}
}

// What a Spawn or Bind brought, and then whatever has arrived of it since, which is newer.
void Arrive(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	const NetworkId id,
	const flecs::entity_t entity,
	const Parts& parts
) {
	// What has arrived since is of a later showing when that one's Spawn is on its way, and isn't this one's.
	if (!client.arriving.contains(id)) {
		Parts merged = parts;
		Parts& received = client.received[id];
		ApplyParts(merged, received);
		received = std::move(merged);
	}
	WriteComponents(world, stage, client, id, entity, parts);
	stage.merge();
	if (!world.is_alive(entity)) {
		return;
	}
	Parts shown = parts;
	std::erase_if(shown, [](const Part& part) { return part.type < kFirstComponentPart; });
	const Parts movement = MovementOf(client.arriving.contains(id) ? parts : client.received[id]);
	if (PlaceEntity(world, stage, client, id, entity, movement, movement)) {
		Parts components = std::move(shown);
		shown = movement;
		shown.insert(shown.end(), components.begin(), components.end());
	}
	stage.merge();
	client.shown[id] = std::move(shown);
	client.unwritten = true; // a parent waited for may be this one
}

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
	ClientReplication& client = SessionOf(world).replicas;
	client.entities[id] = entity; // before its components, one of which may name it
	Arrive(world, stage, client, id, entity, parts);
	if (!world.is_alive(entity)) {
		return;
	}
	// Last, so an observer of it sees the entity in place.
	stage.entity(entity).set<NetworkIdentity>({.id = id});
	stage.merge();
	Relink(world, stage, client, id);
}

// A child that a spawned instance brought, which the Server had destroyed here and now names again, as one hidden for a
// while: made anew from its prefab, under what brought it. Null where this world didn't destroy it so.
flecs::entity MakeAgain(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	const NetworkId anchor,
	const std::string& path
) {
	const auto above = client.entities.find(anchor);
	if (!client.taken.contains({anchor, path}) || above == client.entities.end() || !world.is_alive(above->second)) {
		return {};
	}
	const flecs::entity instance = world.entity(above->second);
	const flecs::entity source = BroughtBy(instance, path);
	const std::size_t end = path.rfind("::");
	const flecs::entity parent = end == std::string::npos ? instance : instance.lookup(path.substr(0, end).c_str());
	if (!source || !parent) {
		return {};
	}
	const flecs::entity_t made = stage.entity().is_a(source.id()).child_of(parent.id()).id();
	stage.entity(made).set_name(path.c_str() + (end == std::string::npos ? 0 : end + 2));
	stage.merge();
	return world.entity(made);
}

// What this world has at `path` from `anchor`, or a null entity.
struct Resolved {
	flecs::entity entity;
	flecs::entity_t home{0}; // the parent it had as it was first bound
	bool before{false};      // it has been bound as this
};

Resolved
Resolve(const flecs::world& world, const ClientReplication& client, const NetworkId anchor, const std::string& path) {
	// The same one as before, wherever it is now; or else from the nearest bound already on the way there, which may
	// have been moved since.
	if (const auto at = client.boundAt.find({anchor, path});
		at != client.boundAt.end() && world.is_alive(at->second.entity)) {
		return {.entity = world.entity(at->second.entity), .home = at->second.home, .before = true};
	}
	flecs::entity found;
	for (std::size_t end = path.rfind("::"); !found && end != std::string::npos && end > 0;
		 end = path.rfind("::", end - 1)) {
		const auto at = client.boundAt.find({anchor, path.substr(0, end)});
		if (at != client.boundAt.end() && world.is_alive(at->second.entity)) {
			found = world.entity(at->second.entity).lookup(path.c_str() + end + 2);
		}
	}
	if (found) {}
	else if (anchor == NetworkId::None) {
		found = world.lookup(path.c_str());
	}
	else if (
		const auto above = client.entities.find(anchor); above != client.entities.end() && world.is_alive(above->second)
	) {
		found = world.entity(above->second).lookup(path.c_str());
	}
	return {.entity = found, .home = found ? found.parent().id() : 0};
}

// What is above it is about to be destroyed, and it isn't: sets it down at the root, and remembers where it was found.
void Keep(
	const flecs::world& world,
	flecs::world& stage,
	const NetworkId anchor,
	const std::string& path,
	const std::uint32_t level
) {
	ClientReplication& client = SessionOf(world).replicas;
	if (level != client.levelNumber) {
		return;
	}
	const Resolved at = Resolve(world, client, anchor, path);
	if (!at.entity) {
		return;
	}
	client.boundAt[{anchor, path}] = {.entity = at.entity.id(), .home = at.home};
	ReparentInPlace(world, stage, at.entity.id(), 0, client.names);
	stage.merge();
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
	const Resolved resolved = Resolve(world, client, anchor, path);
	flecs::entity found = resolved.entity;
	const bool before = resolved.before;
	// Where this world has destroyed its own, as for one hidden for a while, what has the name may be one bound as
	// something else and since moved here. It goes without its name until it moves on.
	if (found
		&& !before
		&& client.taken.contains({anchor, path})
		&& std::ranges::any_of(client.boundAt, [&](const auto& other) {
			   return other.second.entity == found.id() && other.first != std::pair{anchor, path};
		   })) {
		client.names[found.id()] = found.name().c_str();
		stage.entity(found.id()).set_name(nullptr);
		stage.merge();
		found = {};
	}
	if (!found) {
		found = MakeAgain(world, stage, client, anchor, path);
	}
	if (!found) {
		// Often one the Server destroyed and made again: it can't be made here.
		if (client.unbound.emplace(anchor, path).second) {
			ecs::Log(world).warn("[Replication] There is no '{}' here to bind, so it is ignored", path);
		}
		return;
	}
	const flecs::entity_t entity = found.id();
	client.entities[id] = entity;
	const flecs::entity_t home = before ? resolved.home : found.parent().id();
	client.boundAt[{anchor, path}] = {.entity = entity, .home = home};
	if (home != 0) {
		client.homes[id] = home;
	}
	Arrive(world, stage, client, id, entity, parts);
	if (!world.is_alive(entity)) {
		return;
	}
	stage.entity(entity).set<NetworkIdentity>({.id = id});
	stage.merge();
	Relink(world, stage, client, id);
}

// Lets go of an id, and with `destroy` of the entity too.
void Forget(const flecs::world& world, flecs::world& stage, const NetworkId id, const bool destroy) {
	ClientReplication& client = SessionOf(world).replicas;
	SetDownWhatWasPutUnder(world, stage, client, id, destroy);
	if (!destroy) {
		SendHome(world, stage, client, id);
	}
	stage.merge();
	const auto found = client.entities.find(id);
	if (destroy && found != client.entities.end()) {
		for (const auto& [at, bound] : client.boundAt) {
			if (bound.entity == found->second && at.first != NetworkId::None) {
				client.taken.insert(at);
			}
		}
	}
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
	client.shown.erase(id);
	// Unless it has been shown again since, and what is known of it is of that.
	if (!client.known.contains(id)) {
		client.bound.erase(id);
		client.boundInLevel.erase(id);
		client.received.erase(id);
		client.receivedTick.erase(id);
	}
	ForgetLinks(client, id);
	stage.merge();
	Relink(world, stage, client, id);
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
	// False for one whose parent isn't here, which is written once it is.
	const auto write = [&](const NetworkId id, const Parts& parts) {
		const auto found = client.entities.find(id);
		if (found == client.entities.end() || !world.is_alive(found->second)) {
			return true;
		}
		const flecs::entity_t entity = found->second;
		Parts& shown = client.shown[id];
		Parts changed;
		std::ranges::copy_if(parts, std::back_inserter(changed), [&shown](const Part& part) {
			return !std::ranges::contains(shown, part);
		});
		if (changed.empty()) {
			return true;
		}
		WriteComponents(world, stage, client, id, entity, changed);
		const Parts moved = MovementOf(changed);
		if (!moved.empty() && !PlaceEntity(world, stage, client, id, entity, MovementOf(parts), moved)) {
			// Without its movement, which is then written again however it reads once the parent is here.
			shown = parts;
			std::erase_if(shown, [](const Part& part) { return part.type < kFirstComponentPart; });
			return false;
		}
		shown = parts;
		return true;
	};
	std::vector<NetworkId> waiting;
	for (const auto& [id, parts] : client.received) {
		if (!write(id, parts)) {
			waiting.push_back(id);
		}
	}
	// One that waited for another to move out from under it may go now.
	for (std::size_t before = 0; before != waiting.size();) {
		before = waiting.size();
		std::erase_if(waiting, [&](const NetworkId id) { return write(id, client.received.at(id)); });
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
// holds with those made since. `differs` is given what of `current` doesn't go to this Client as it is: what is too
// large for a message among it.
std::vector<std::vector<std::byte>> PackState(
	const flecs::world& world,
	Session& session,
	const std::uint32_t tick,
	const std::deque<SentState>& history,
	const SentState* baseline,
	const LatestState& current,
	std::vector<std::pair<NetworkId, std::optional<Parts>>>& differs,
	PeerReplication& replication,
	const bool syncing,
	const std::size_t largest
) {
	std::vector<std::vector<std::byte>> bodies(1);
	std::vector<NetworkId> leftOut;
	std::vector<std::pair<NetworkId, Parts>> trimmedParts;
	Encoder encoder{.types = PartTypes(world)};
	std::size_t newBytes = 0;
	// Whether any entity may go to this Client as other than it goes to all.
	const bool narrows = !replication.hidden.empty() || AnyOwnerOnlyType(world);
	// New entities take the send's budget from where the last one ran out of it, and round again: starting from the
	// lowest id each time, those far from it would have no turn while no send is confirmed.
	const auto from = current.lower_bound(replication.nextNew);
	std::optional<NetworkId> ranOut;
	// Where each send since the Baseline has got to: all are in NetworkId order, as `current` is.
	struct Cursor {
		LatestState::const_iterator at;
		LatestState::const_iterator end;
		const SentState* sent;
	};
	std::vector<Cursor> since;
	for (const auto& [first, last] : {std::pair{from, current.end()}, std::pair{current.begin(), from}}) {
		if (first == last) {
			continue;
		}
		since.clear();
		for (const SentState& sent : history) {
			if (baseline != nullptr && sent.tick > baseline->tick) {
				since.push_back({sent.state->lower_bound(first->first), sent.state->end(), &sent});
			}
		}
		for (auto entity = first; entity != last; ++entity) {
			const auto& [id, parts] = *entity;
			// While a queue still waits, an entity goes in a send only once the Client has reported its Spawn: one it
			// didn't know would keep it from confirming any send of the whole sync. One shown again also waits: state
			// that overtook the Destroy of the earlier showing would be confirmed, and then lost with it.
			if (!replication.spawned.contains(id)
				|| ((syncing || replication.hiddenAt.contains(id)) && replication.unheard.contains(id))) {
				leftOut.push_back(id);
				continue;
			}
			const Parts* before = nullptr;
			if (baseline != nullptr) {
				const auto found = baseline->state->find(id);
				before = found == baseline->state->end() ? nullptr : baseline->As(id, found->second);
			}
			if (const auto moved = replication.detached.find(id); moved != replication.detached.end()) {
				if (baseline != nullptr && baseline->tick > moved->second) {
					replication.detached.erase(moved);
				}
				else {
					before = nullptr;
				}
			}
			if (before == nullptr && newBytes >= kNewEntityBytesPerSend) {
				if (!ranOut) {
					ranOut = id;
				}
				leftOut.push_back(id);
				continue;
			}
			encoder.since.clear();
			for (auto& [at, end, sent] : since) {
				while (at != end && at->first < id) {
					++at;
				}
				if (at != end && at->first == id) {
					if (const Parts* was = sent->As(id, at->second)) {
						encoder.since.push_back(was);
					}
				}
			}
			std::optional<Parts> own;
			if (narrows) {
				own = PartsFor(world, replication, id, session.authority.replicas.at(id).entity, parts);
			}
			std::optional<Parts> trimmed;
			if (!EncodeFitting(
					world,
					session,
					encoder,
					id,
					own ? *own : parts,
					before,
					largest - kStateHeader,
					trimmed
				)) {
				leftOut.push_back(id);
				continue;
			}
			if (trimmed) {
				trimmedParts.emplace_back(id, std::move(*trimmed));
			}
			else if (own) {
				trimmedParts.emplace_back(id, std::move(*own));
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
	differs.reserve(leftOut.size() + trimmedParts.size());
	for (const NetworkId id : leftOut) {
		differs.emplace_back(id, std::nullopt);
	}
	for (auto& [id, parts] : trimmedParts) {
		differs.emplace_back(id, std::move(parts));
	}
	std::ranges::sort(differs, {}, [](const auto& entry) { return entry.first; });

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

	std::vector<std::pair<NetworkId, std::optional<Parts>>> differs;
	const std::vector<std::vector<std::byte>> messages = PackState(
		world,
		SessionOf(world),
		tick,
		replication.history,
		baseline,
		*current,
		differs,
		replication,
		!peer.reliable.Empty(),
		largest
	);
	// With nothing to tell, the Client already shows this: a value it may have been shown and that is since changed back
	// counts as something to tell.
	const bool nothing = messages.size() == 1 && messages.front().size() == kStateHeader;
	const auto leftOut = std::ranges::count_if(differs, [](const auto& entry) { return !entry.second; });
	if (nothing && (baseline != nullptr || std::cmp_equal(leftOut, current->size()))) {
		return;
	}
	for (const std::vector<std::byte>& message : messages) {
		peer.transport->Send(connection, Lane::Unreliable, message);
	}
	replication.history.push_back({.tick = tick, .state = current, .own = std::move(differs)});
	while (replication.history.size() > kSendHistory) {
		replication.history.pop_front();
	}
}

// A destroyed entity that brought one a Client is about to be sent is gone there, if it ever was there, and has to be
// made again first.
void ForgetGoneAnchors(const ServerReplication& server, PeerReplication& replication) {
	for (const auto& [id, replica] : server.replicas) {
		if (replica.gone || replication.spawned.contains(id) || replication.hidden.contains(id)) {
			continue;
		}
		for (NetworkId at = replica.anchor; at != NetworkId::None;) {
			const ServerReplication::Replica& anchor = server.replicas.at(at);
			if (!anchor.gone) {
				break;
			}
			replication.spawned.erase(at);
			at = anchor.anchor;
		}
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
			flecs::world stage = it.stage();
			WriteReceived(it.world(), stage);
			FollowParents(it.world(), stage, SessionOf(it.world()).replicas);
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
		auto before = BoundAsBefore(world, server, entity);
		auto described = before ? std::move(*before) : Describe(world, server, entity);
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
		// A Client has it below these, as it comes by it.
		for (flecs::entity above = replica.home != 0 && world.is_alive(replica.home) ? world.entity(replica.home)
																					 : flecs::entity{};
			 above;
			 above = above.parent()) {
			if (const NetworkId of = ServerIdOf(world, server, above.id()); of != NetworkId::None) {
				replica.under.insert(of);
			}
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
	for (const NetworkId id : level) {
		session.authority.ids.erase(session.authority.replicas.at(id).entity);
	}
	// Ahead of the news of the next Level, as a Client unloads its own on hearing it.
	SendDetaches(
		world,
		session,
		level,
		level,
		[&session](Peer& peer, const ConnectionId connection, const auto& frame, const std::uint32_t about) {
			session.outbox.push_back({
				.transport = peer.transport,
				.connection = connection,
				.shared = frame,
				.about = about,
			});
		}
	);
	// What waits about the Level being left is of no use to anyone.
	for (auto& [connection, peer] : session.peers) {
		peer.reliable.Drop(level);
	}
	for (const NetworkId id : level) {
		Erase(session, id);
	}
}

void UpdateVisibility(const flecs::world& world) {
	Session& session = SessionOf(world);
	const bool owners = AnyOwnerOnlyType(world);
	const auto joined = [&world](const auto& entry) {
		return entry.second.client != 0 && world.is_alive(entry.second.client);
	};
	if ((!session.filtered && !owners) || std::ranges::none_of(session.peers, joined)) {
		return;
	}
	const auto tick = ecs::HasSingleton<fixed_step::FixedStepState>(world)
						  ? static_cast<std::uint32_t>(world.get<fixed_step::FixedStepState>().tick)
						  : 0;
	const Sights sights{world, session.authority};
	for (auto& [connection, peer] : session.peers) {
		if (peer.client == 0 || !world.is_alive(peer.client)) {
			continue;
		}
		PeerReplication& replication = peer.replication;
		Sight sight = sights.Of(world.entity(peer.client), session.filter, replication.hidden, owners);
		std::vector<NetworkId> hidden;
		std::ranges::set_difference(sight.hidden, replication.hidden, std::back_inserter(hidden));
		std::set<NetworkId> changed{hidden.begin(), hidden.end()};
		std::ranges::set_difference(replication.hidden, sight.hidden, std::inserter(changed, changed.end()));
		const std::set<NetworkId> owned = std::exchange(replication.owned, std::move(sight.owned));
		replication.hidden = std::move(sight.hidden);
		Hide(world, session, peer, connection, hidden, tick);
		if (owners) {
			ChangeOwner(world, session, peer, connection, owned);
		}
		// An Ordered component naming one of them is to read otherwise now, and isn't sent again by itself.
		if (changed.empty() || !AnyOrderedType(world)) {
			continue;
		}
		for (const NetworkId id : replication.spawned) {
			ServerReplication::Replica& replica = session.authority.replicas.at(id);
			for (const PartId part : OrderedParts(world)) {
				if (NamesAny(world, session, replica, part, changed)) {
					UpdateOrdered(world, session, id, replica);
					ResendOrdered(world, session, id, replica, part, peer, connection);
				}
			}
		}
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
		ForgetGoneAnchors(session.authority, peer.replication);
		// The destroyed ones' Destroys go behind every Spawn and Bind, which may move something out from under them.
		std::vector<NetworkId> gone;
		for (const auto& [id, found] : SpawnOrder(world, session.authority, peer.replication)) {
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
			const auto hiddenAt = peer.replication.hiddenAt.find(id);
			AppendUint32(frame, hiddenAt == peer.replication.hiddenAt.end() ? 0 : hiddenAt->second);
			Parts parts = alive ? Capture(world, session.authority, replica) : Parts{};
			if (auto own = PartsFor(world, peer.replication, id, replica.entity, parts)) {
				parts = std::move(*own);
			}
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
				gone.push_back(id);
			}
		}
		// All of them ahead of the first Destroy, which may take what a later one is about.
		for (const NetworkId id : gone) {
			QueueKeeps(world, session.authority, peer, connection, id);
		}
		for (const NetworkId id : gone) {
			std::vector<std::byte> destroy = Frame(FrameKind::Destroy);
			AppendUint32(destroy, static_cast<std::uint32_t>(id));
			QueueReliable(world, peer, connection, destroy);
		}
	}
}

void SendDestroys(const flecs::world& world) {
	Session& session = SessionOf(world);
	ServerReplication& server = session.authority;
	std::erase_if(server.released, [&world](const auto& entry) { return !world.is_alive(entry.first); });
	std::vector<std::pair<NetworkId, FrameKind>> telling;
	const auto tell = [&telling](const NetworkId id, const FrameKind kind) { telling.emplace_back(id, kind); };
	const auto send = [&](const NetworkId id, const FrameKind kind) {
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
	std::vector<NetworkId> over;        // to be forgotten
	std::vector<NetworkId> destroyed;   // to be remembered as destroyed, for later joiners
	std::set<NetworkId> released;       // dropped while alive, and what is anchored to them goes with them
	std::set<NetworkId> destroyedAlive; // of those, the ones a Client destroys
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
			kept.prefab = replica.prefab;
			kept.path = replica.path;
			kept.home = replica.home;
			kept.anchor = replica.anchor == NetworkId::None ? 0 : server.replicas.at(replica.anchor).entity;
			// One brought by an instance that is destroyed on the Client goes with it, wherever it has been moved.
			const bool instance = replica.path.empty() || destroyedAlive.contains(replica.anchor);
			if (instance) {
				destroyedAlive.insert(id);
			}
			tell(id, instance ? FrameKind::Destroy : FrameKind::Release);
			over.push_back(id);
		}
		else if (replica.path.empty()) {
			tell(id, FrameKind::Destroy);
			if (LeftBehind(world, server, id)) {
				replica.gone = true;
				replica.secret = !replica.level && HiddenFromAny(session, id);
			}
			else {
				over.push_back(id);
			}
		}
		else if (replica.replaced) {
			tell(id, FrameKind::Release);
			over.push_back(id);
		}
		else {
			replica.gone = true;
			replica.secret = !replica.level && HiddenFromAny(session, id);
			tell(id, FrameKind::Destroy);
			destroyed.push_back(id);
		}
	}
	std::set<NetworkId> going;
	std::set<NetworkId> told;
	for (const auto& [id, kind] : telling) {
		told.insert(id);
		if (kind == FrameKind::Destroy) {
			going.insert(id);
		}
	}
	SendDetaches(
		world,
		session,
		going,
		told,
		[&world](Peer& peer, const ConnectionId connection, const auto& frame, const std::uint32_t about) {
			QueueReliable(world, peer, connection, *frame, about);
		}
	);
	// All of them ahead of the first Destroy, which may take what a later one is about.
	for (const auto& [id, kind] : telling) {
		if (kind != FrameKind::Destroy) {
			continue;
		}
		for (auto& [connection, peer] : session.peers) {
			if (peer.replication.spawned.contains(id)) {
				QueueKeeps(world, server, peer, connection, id);
			}
		}
	}
	for (const auto& [id, kind] : telling) {
		send(id, kind);
	}
	// Before they are erased with their anchors.
	for (const NetworkId id : released) {
		std::vector<std::string>& gone = server.released[server.replicas.at(id).entity].gone;
		GoneUnder(server, id, {}, [&gone](const NetworkId, const std::string& path) { gone.push_back(path); });
	}
	// And those kept for what they had brought, once that has gone too.
	for (const auto& [id, replica] : server.replicas) {
		if (replica.gone && replica.path.empty() && !LeftBehind(world, server, id)) {
			over.push_back(id);
		}
	}
	for (const NetworkId id : over) {
		Erase(session, id);
	}
	EraseCovered(world, session, over, destroyed);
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
			current->emplace(id, Capture(world, session.authority, replica));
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

namespace {

// A Spawn or Bind has named `id`: state of the sends of `since` or before is of an earlier showing of it.
void NoteShowing(ClientReplication& client, const NetworkId id, const std::uint32_t since) {
	client.known.insert(id);
	++client.arriving[id];
	if (since != 0) {
		client.receivedTick[id] = since;
	}
}

// One of the Spawns and Binds that arrived is about to be applied.
void NoteApplying(const flecs::world& world, const NetworkId id) {
	auto& arriving = SessionOf(world).replicas.arriving;
	if (const auto found = arriving.find(id); found != arriving.end() && --found->second == 0) {
		arriving.erase(found);
	}
}

} // namespace

std::optional<std::string> ReceiveSpawn(const flecs::world& world, std::span<const std::byte> body) {
	Session& session = SessionOf(world);
	auto prefab = TakeString(body);
	const auto since = prefab ? TakeUint32(body) : std::nullopt;
	const auto first = since ? TakeEntity(world, body, PartTypes(world), session.encoding) : std::nullopt;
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
	NoteShowing(session.replicas, first->id, *since);
	QueueAction(
		world,
		[id = first->id,
		 prefab = std::move(*prefab),
		 parts = std::move(parts)](const flecs::world& real, flecs::world& stage) {
			NoteApplying(real, id);
			Spawn(real, stage, id, prefab, parts);
		}
	);
	return std::nullopt;
}

std::optional<std::string> ReceiveBind(const flecs::world& world, std::span<const std::byte> body) {
	Session& session = SessionOf(world);
	const auto anchor = TakeUint32(body);
	auto path = anchor ? TakeString(body) : std::nullopt;
	const auto since = path ? TakeUint32(body) : std::nullopt;
	const auto first = since ? TakeEntity(world, body, PartTypes(world), session.encoding) : std::nullopt;
	if (!first || !body.empty()) {
		return "a bind from the Server doesn't decode";
	}
	ClientReplication& client = session.replicas;
	const auto above = static_cast<NetworkId>(*anchor);
	NoteShowing(client, first->id, *since);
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
		) {
			NoteApplying(real, id);
			Bind(real, stage, id, above, path, parts, level);
		}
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

bool ReceiveKeep(const flecs::world& world, std::span<const std::byte> body) {
	const auto anchor = TakeUint32(body);
	auto path = anchor ? TakeString(body) : std::nullopt;
	if (!path || !body.empty()) {
		return false;
	}
	QueueAction(
		world,
		[above = static_cast<NetworkId>(*anchor),
		 path = std::move(*path),
		 level = SessionOf(world).replicas.levelNumber](const flecs::world& real, flecs::world& stage) {
			Keep(real, stage, above, path, level);
		}
	);
	return true;
}

bool ReceiveDetach(const flecs::world& world, std::span<const std::byte> body) {
	Session& session = SessionOf(world);
	const auto tick = TakeUint32(body);
	const auto change = tick ? TakeEntity(world, body, PartTypes(world), session.encoding) : std::nullopt;
	if (!change || !body.empty()) {
		return false;
	}
	ClientReplication& client = session.replicas;
	const NetworkId id = change->id;
	if (!client.known.contains(id)) {
		return true;
	}
	// A state from no later than this, still on its way, is older.
	std::uint32_t& newest = client.receivedTick[id];
	if (*tick >= newest) {
		newest = *tick;
		ApplyParts(client.received[id], change->parts);
	}
	// In its turn, ahead of the Destroy it warns of.
	QueueAction(world, [id](const flecs::world& real, flecs::world& stage) {
		ClientReplication& replicas = SessionOf(real).replicas;
		const auto found = replicas.entities.find(id);
		const auto state = replicas.received.find(id);
		if (found == replicas.entities.end() || state == replicas.received.end() || !real.is_alive(found->second)) {
			return;
		}
		const Parts movement = MovementOf(state->second);
		if (PlaceEntity(real, stage, replicas, id, found->second, movement, movement)) {
			Parts& shown = replicas.shown[id];
			std::erase_if(shown, [](const Part& part) { return part.type < kFirstComponentPart; });
			shown.insert(shown.begin(), movement.begin(), movement.end());
		}
		else {
			std::erase_if(replicas.shown[id], [](const Part& part) { return part.type < kFirstComponentPart; });
			replicas.unwritten = true;
		}
	});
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
	// The next Level's paths are its own.
	std::erase_if(client.boundAt, [](const auto& entry) { return entry.first.first == NetworkId::None; });
	flecs::world queued = stage;
	// What the Server has said has left the Level goes now, as the Level may be unloaded before its turn comes.
	std::set<flecs::entity_t> entitiesOfLevel;
	for (const NetworkId id : client.boundInLevel) {
		if (const auto found = client.entities.find(id); found != client.entities.end()) {
			entitiesOfLevel.insert(found->second);
		}
	}
	std::vector<NetworkId> moved;
	for (const auto& [id, placement] : client.placed) {
		moved.push_back(id);
	}
	for (const NetworkId id : moved) {
		const auto found = client.entities.find(id);
		const auto state = client.received.find(id);
		if (client.boundInLevel.contains(id)
			|| found == client.entities.end()
			|| state == client.received.end()
			|| !world.is_alive(found->second)) {
			continue;
		}
		const auto placement = PlacementIn(state->second);
		if (!placement || (placement->place == Place::Child && client.boundInLevel.contains(placement->parent))) {
			continue;
		}
		bool under = false;
		for (flecs::entity above = world.entity(found->second).parent(); above; above = above.parent()) {
			under = under || entitiesOfLevel.contains(above.id());
		}
		if (under) {
			const Parts movement = MovementOf(state->second);
			PlaceEntity(world, queued, client, id, found->second, movement, movement);
		}
	}
	const std::set<NetworkId> level = std::exchange(client.boundInLevel, {});
	// Back under the Level first, so that unloading it takes them.
	for (const NetworkId id : level) {
		SendHome(world, queued, client, id);
	}
	for (const NetworkId id : level) {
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
		ForgetLinks(client, id);
	}
	for (const NetworkId id : level) {
		Relink(world, stage, client, id);
	}
}

void ForgetReplicas(const flecs::world& world) {
	Session& session = SessionOf(world);
	ClientReplication client = std::exchange(session.replicas, {});
	flecs::world real = world;
	// What is of the Level stays: out from under what is about to go, and no longer naming it.
	for (const NetworkId id : client.boundInLevel) {
		SendHome(world, real, client, id);
	}
	std::vector<NetworkId> over;
	for (auto at = client.entities.begin(); at != client.entities.end();) {
		if (client.boundInLevel.contains(at->first)) {
			++at;
			continue;
		}
		// What a spawned prefab brought is spawned too, wherever it has been moved.
		if (world.is_alive(at->second)) {
			world.entity(at->second).destruct();
		}
		over.push_back(at->first);
		at = client.entities.erase(at);
	}
	for (const NetworkId id : over) {
		Relink(world, real, client, id);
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
