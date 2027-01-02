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
#include "handshake.hpp"
#include "movement.hpp"
#include "ordered.hpp"
#include "replication_shared.hpp"
#include "session_state.hpp"
#include "visibility.hpp"

namespace engine::networking {

namespace {

// On an entity that was refused replication, so it is reported once.
struct ReplicationRefused {};

constexpr std::size_t kStateHeader = 1 + 5 * sizeof(std::uint32_t);
// The most of one send taken by entities the Baseline lacks: those just spawned, or, once a Client has confirmed
// nothing for a history of sends, every one. The rest follow as sends are confirmed. Without a limit, a Client whose
// link had stalled would be sent everything in each send from then on, more than a slow link carries, and would never
// receive all of one to confirm it.
constexpr std::size_t kNewEntityBytesPerSend = 8 * 1024;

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

} // namespace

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

int Depth(flecs::entity entity) {
	int depth = 0;
	while ((entity = entity.parent())) {
		++depth;
	}
	return depth;
}

namespace {

bool InPrefab(const flecs::entity entity) {
	for (flecs::entity step = entity; step; step = step.parent()) {
		if (step.has(flecs::Prefab)) {
			return true;
		}
	}
	return false;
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

// Takes from a Client the owner-only components it was given of an entity it is about to forget: `kept` says the entity
// stays there, so they are removed from it. Who owns it may change with no one to tell the Client from then on.
void TakeOwners(
	const flecs::world& world,
	Peer& peer,
	const ConnectionId connection,
	const NetworkId id,
	const flecs::entity_t entity,
	const bool kept
) {
	std::set<std::pair<flecs::entity_t, PartId>>& given = peer.replication.given;
	for (auto at = given.lower_bound({entity, 0}); at != given.end() && at->first == entity; at = given.erase(at)) {
		if (kept) {
			// About nothing, so that dropping what waits about the entity later leaves it.
			QueueReliable(world, peer, connection, RemovedFrame(id, at->second));
		}
	}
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
		TakeOwners(world, peer, connection, id, replica.entity, !destroy);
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
		AppendUint32(message, replication.quietTick);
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
		// A Client can't tell an entity at rest from a lost send, so it is told there was nothing: a state of no parts.
		if (baseline != nullptr) {
			replication.quietTick = tick;
			if (replication.quietRun < kQuietMarks) {
				++replication.quietRun;
				std::vector<std::byte> mark = Frame(FrameKind::State);
				for (const std::uint32_t value : {tick, 0U, 0U, 0U, tick}) {
					AppendUint32(mark, value);
				}
				peer.transport->Send(connection, Lane::Unreliable, mark);
			}
		}
		return;
	}
	replication.quietRun = 0;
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

void MarkTeleport(const flecs::entity entity) {
	const auto* current = entity.try_get<TeleportCount>();
	const int count = current == nullptr ? 0 : current->count;
	entity.set<TeleportCount>({.count = static_cast<std::uint8_t>((count + 1) % kTeleportCounts)});
}

void RegisterReplication(const flecs::world& world) {
	// Another entity's Teleports aren't a copy's.
	world.component<TeleportCount>().add(flecs::OnInstantiate, flecs::DontInherit);
	world.component<Replicated>();
	world.component<NoMovementReplication>();
	world.component<ReplicationRefused>();
	// A copy of a replicated entity is another entity, without its Network Id.
	world.component<NetworkIdentity>().member<std::uint32_t>("id").add(flecs::OnInstantiate, flecs::DontInherit);

	RegisterReplicaClient(world);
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
	const auto takeOwners = [&](const NetworkId id, const flecs::entity_t entity, const bool kept) {
		for (auto& [connection, peer] : session.peers) {
			TakeOwners(world, peer, connection, id, entity, kept);
		}
	};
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
			takeOwners(id, replica.entity, !instance);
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
			takeOwners(id, replica.entity, true);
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

void ForgetReplicas(const flecs::world& world) {
	ForgetReceived(world);
	world.remove_all<NetworkIdentity>();
	ServerReplication& server = SessionOf(world).authority;
	server.replicas.clear();
	server.named.clear();
	server.released.clear();
	server.ids.clear();
	server.tooLarge.clear();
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
