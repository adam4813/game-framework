// A Remote Client's half of replication.hpp: what it receives of its Server's entities, and writes to its own.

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
#include "engine/spatial/spatial_components.hpp"
#include "message_registry.hpp"
#include "movement.hpp"
#include "replication_shared.hpp"

namespace engine::networking {

namespace {

// How often a Client repeats a report that says nothing new.
constexpr std::chrono::milliseconds kReportAgain{100};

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
} // namespace

bool PlaceUnder(
	const flecs::world& world,
	flecs::world& stage,
	ClientReplication& client,
	const NetworkId id,
	const flecs::entity_t entity,
	const Placement& placement
) {
	const auto last = client.placed.find(id);
	const bool moves = placement != (last == client.placed.end() ? Placement{} : last->second);
	if (moves) {
		stage.merge(); // what it goes under may have been written a moment ago
		flecs::entity_t target = 0;
		bool missing = false;
		if (placement.place == Place::Home) {
			target = HomeOf(world, client, id);
		}
		else if (placement.place == Place::Child) {
			const auto found = client.entities.find(placement.parent);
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
		client.placed[id] = placement;
	}
	const flecs::entity parent = world.entity(entity).parent();
	if (parent && IdOf(world, parent) != NetworkId::None) {
		client.attached.insert(id);
	}
	else {
		client.attached.erase(id);
	}
	return true;
}

namespace {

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
	if (!PlaceUnder(world, stage, client, id, entity, *placement)) {
		return false;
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

// For an entity moved other than from its samples, which must then be written to it again.
void Rewrite(ClientReplication& client, const NetworkId id) {
	if (const auto track = client.tracks.find(id); track != client.tracks.end()) {
		Restart(track->second, track->second.parent);
	}
}

// Back under the parent it was bound under, where it is in the world, for an entity that stays when what the Server has
// said of it no longer holds.
void SendHome(const flecs::world& world, flecs::world& stage, ClientReplication& client, const NetworkId id) {
	const auto found = client.entities.find(id);
	if (client.placed.contains(id) && found != client.entities.end() && world.is_alive(found->second)) {
		const flecs::entity_t home = HomeOf(world, client, id);
		if (home == 0 || !IsUnder(world.entity(home), found->second)) {
			ReparentInPlace(world, stage, found->second, home, client.names);
			Rewrite(client, id);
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
		Rewrite(client, other);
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
	// What has arrived since is shown when the clock gets there, unless nothing will show it.
	const bool asSent = client.arriving.contains(id) || IsInterpolated(world, client, id, entity);
	const Parts movement = MovementOf(asSent ? parts : client.received[id]);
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
		// An interpolated entity's movement is written from its samples, not here.
		if (IsInterpolated(world, client, id, entity)) {
			shown = parts;
			std::erase_if(shown, [](const Part& part) { return part.type < kFirstComponentPart; });
			return true;
		}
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

void RegisterReplicaClient(const flecs::world& world) {
	// On the Tick, in its first phase, so the game's systems and prediction see the Server's state.
	world.system("NetworkApplyState")
		.kind(flecs::OnLoad)
		.immediate()
		.run([](flecs::iter& it) {
			flecs::world stage = it.stage();
			WriteReceived(it.world(), stage);
			WriteTickPoses(it.world(), stage, SessionOf(it.world()).replicas);
			FollowParents(it.world(), stage, SessionOf(it.world()).replicas);
			while (it.next()) {}
		})
		.add<ecs::FixedStep>()
		.add<ecs::RemoteClientOnly>();

	// Each Frame, after the simulation and before WorldTransforms are propagated and drawn. Not Pausable: the Server
	// goes on.
	world.system("NetworkShowState")
		.kind(flecs::PostUpdate)
		.immediate()
		.run([](flecs::iter& it) {
			WriteDrawPoses(it.world(), SessionOf(it.world()).replicas);
			while (it.next()) {}
		})
		.add<ecs::RemoteClientOnly>();
}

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
	StartTrack(session.replicas, first->id, *since, parts);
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
	StartTrack(client, first->id, *since, parts);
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
	client.tracks.erase(id);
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
		if (IsInterpolated(real, replicas, id, found->second)) {
			DetachTrack(
				real,
				stage,
				replicas,
				id,
				found->second,
				static_cast<std::uint32_t>(replicas.receivedTick[id]),
				movement
			);
		}
		else if (PlaceEntity(real, stage, replicas, id, found->second, movement, movement)) {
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
	const auto quiet = TakeUint32(body);
	// A state of no parts says only that nothing had changed.
	const bool mark = quiet && *count == 0 && *index == 0 && body.empty();
	if (!quiet || (!mark && *index >= *count)) {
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
	HearServerTick(world, client, *tick);
	client.unchangedTick = std::max(client.unchangedTick, *quiet);
	if (mark || *tick <= client.wholeTick) {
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
			AddSample(client, change.id, *tick, client.received[change.id]);
		}
	}
	ClientReplication::Assembly& send = client.assemblies[*tick];
	send.baseline = *baseline;
	send.count = *count;
	send.parts.insert_or_assign(*index, std::move(changes));
	if (send.parts.size() >= send.count) {
		client.unchangedTick = std::max(client.unchangedTick, *tick); // what it left out hadn't changed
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
	// No move is blended across the change: each that stays starts over from its newest state.
	for (auto& [id, track] : client.tracks) {
		if (track.samples.size() > 1) {
			track.samples.erase(track.samples.begin(), std::prev(track.samples.end()));
		}
		Restart(track, track.parent);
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
		client.tracks.erase(id);
		client.pieces.Drop(static_cast<std::uint32_t>(id));
		ForgetLinks(client, id);
	}
	for (const NetworkId id : level) {
		Relink(world, stage, client, id);
	}
}

void ForgetReceived(const flecs::world& world) {
	ClientReplication client = std::exchange(SessionOf(world).replicas, {});
	if (ecs::IsRegistered<PlaybackClock>(world)) {
		world.remove<PlaybackClock>();
	}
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
}

} // namespace engine::networking
