#include "ordered.hpp"

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

#include "component_parts.hpp"
#include "engine/ecs/ecs.hpp"
#include "handshake.hpp"
#include "session_state.hpp"
#include "split.hpp"
#include "value_codec.hpp"

namespace engine::networking {

namespace {

using Bytes = std::vector<std::byte>;

// [kind u8][Network Id u32][PartId u32][ChangeKind u8]
constexpr std::size_t kChangeHeader = 2 + 2 * sizeof(std::uint32_t);

enum class ChangeKind : std::uint8_t {
	Whole = 0,
	Delta = 1, // the bytes are the game's
	Removed = 2,
};

Session& SessionOf(const flecs::world& world) { return *world.get<SessionState>().session; }

// ── a Server ─────────────────────────────────────────────────────────────────

Bytes ChangeFrame(
	const NetworkId id,
	const PartId part,
	const ChangeKind kind,
	const std::span<const std::byte> value
) {
	Bytes frame{static_cast<std::byte>(FrameKind::Change)};
	frame.reserve(2 + 2 * sizeof(std::uint32_t) + value.size());
	AppendUint32(frame, static_cast<std::uint32_t>(id));
	AppendUint32(frame, part);
	frame.push_back(static_cast<std::byte>(kind));
	frame.insert(frame.end(), value.begin(), value.end());
	return frame;
}

bool Has(const Session& session, const NetworkId id) {
	return std::ranges::any_of(session.peers, [id](const auto& entry) {
		return entry.second.replication.spawned.contains(id);
	});
}

// Queues one change, behind the Messages waiting, for each Client that has the entity.
void Emit(Session& session, const NetworkId id, const PartId part, const std::shared_ptr<const Bytes>& frame) {
	for (const auto& [connection, peer] : session.peers) {
		if (peer.replication.spawned.contains(id)) {
			session.outbox.push_back({
				.transport = peer.transport,
				.connection = connection,
				.shared = frame,
				.about = static_cast<std::uint32_t>(id),
				.part = part,
			});
		}
	}
}

// Whether an entity it names has since gained or lost its Network Id.
bool Renamed(const flecs::world& world, const Session& session, const TrackedComponent& tracked) {
	return std::ranges::any_of(tracked.names, [&](const auto& named) {
		return static_cast<std::uint32_t>(ServerIdOf(world, session.authority, named.first)) != named.second;
	});
}

// The frame holding the whole of what is tracked, made once for each change. Null when the value can't be encoded or is
// more than a Client accepts, which a type with delta functions then owes, and reports once.
std::shared_ptr<const Bytes> WholeFrame(
	const flecs::world& world,
	const Session& session,
	const NetworkId id,
	const PartId part,
	const flecs::entity entity,
	TrackedComponent& tracked
) {
	if (tracked.frame) {
		return tracked.frame;
	}
	const MarkedType& marked = MarkedAt(world, part);
	std::optional<Bytes> encoded;
	// A type with delta functions keeps no encoding: its value is encoded only when a Client needs all of it.
	if (marked.type.write && !marked.tag) {
		tracked.names.clear();
		encoded = EncodeMarked(
			world,
			marked,
			ecs_get_id(world, entity, marked.type.type),
			ServerCodec(world, session.authority, &tracked.names)
		);
		if (!encoded) {
			if (!std::exchange(tracked.wholeOwed, true)) {
				WarnUnencodable(world, marked, entity);
			}
			return nullptr;
		}
	}
	const Bytes& value = encoded ? *encoded : tracked.bytes;
	const bool json = session.encoding == MessageEncoding::Json && !marked.tag;
	Bytes frame =
		ChangeFrame(id, part, ChangeKind::Whole, json ? DumpJson(PartTypes(world)[part].toJson(world, value)) : value);
	if (frame.size() > kMaxSplitBytes) {
		// Only a type with delta functions would otherwise go on to send changes to what never arrived.
		if (!marked.type.write || !std::exchange(tracked.wholeOwed, true)) {
			ecs::Log(world).error(
				"[Replication] {} on '{}' needs {} bytes, more than a Client accepts ({}); it isn't sent",
				marked.name,
				entity.path().c_str(),
				frame.size(),
				kMaxSplitBytes
			);
		}
		return nullptr;
	}
	tracked.frame = std::make_shared<const Bytes>(std::move(frame));
	return tracked.frame;
}

// Compares one component of a replica with what was last found, and queues what has changed.
void Update(
	const flecs::world& world,
	Session& session,
	const NetworkId id,
	ServerReplication::Replica& replica,
	const flecs::entity entity,
	const PartId part
) {
	const MarkedType& marked = MarkedAt(world, part);
	const flecs::id_t type = marked.type.type;
	if (!entity.owns(type)) {
		const auto was = replica.ordered.find(part);
		if (was == replica.ordered.end()) {
			return;
		}
		if (was->second.present) {
			Emit(session, id, part, std::make_shared<const Bytes>(ChangeFrame(id, part, ChangeKind::Removed, {})));
		}
		replica.ordered.erase(was);
		return;
	}
	TrackedComponent& tracked = replica.ordered[part];
	replica.had.insert(type);
	const bool added = !tracked.present;
	const bool renamed = marked.entities && Renamed(world, session, tracked);

	if (marked.type.write) {
		Bytes delta;
		// Called as the component is first found too, so that the next change starts from the whole sent now.
		const DeltaResult written = marked.type.write(ecs_get_mut_id(world, entity, type), delta);
		tracked.present = true;
		// While the whole is owed every Tick tries it again: what stood in its way may be put right without a word.
		if (!added && written == DeltaResult::Nothing && !tracked.wholeOwed && !renamed) {
			return;
		}
		tracked.frame.reset();
		if (!Has(session, id)) {
			return;
		}
		// A change too large to be accepted goes as the whole too, which then says that it is.
		if (!added && !tracked.wholeOwed && !renamed && written == DeltaResult::Change) {
			auto change = std::make_shared<const Bytes>(ChangeFrame(id, part, ChangeKind::Delta, delta));
			if (change->size() <= kMaxSplitBytes) {
				Emit(session, id, part, change);
				return;
			}
		}
		if (const auto frame = WholeFrame(world, session, id, part, entity, tracked)) {
			tracked.wholeOwed = false;
			Emit(session, id, part, frame);
		}
		return;
	}

	const void* value = marked.tag ? nullptr : ecs_get_id(world, entity, type);
	if (!marked.tag) {
		// A copy is compared where the type has ==, which costs far less than encoding a large value that hasn't changed.
		if (marked.type.equals != nullptr) {
			if (tracked.value && !renamed && marked.type.equals(tracked.value.get(), value)) {
				return;
			}
			tracked.value = marked.type.clone(value);
		}
		std::vector<std::pair<flecs::entity_t, std::uint32_t>> names;
		std::optional<Bytes> bytes = EncodeMarked(world, marked, value, ServerCodec(world, session.authority, &names));
		if (!bytes) {
			WarnUnencodable(world, marked, entity);
			return;
		}
		tracked.names = std::move(names);
		if (!added && *bytes == tracked.bytes) {
			return;
		}
		tracked.bytes = std::move(*bytes);
	}
	else if (!added) {
		return;
	}
	tracked.present = true;
	tracked.frame.reset();
	if (Has(session, id)) {
		if (const auto frame = WholeFrame(world, session, id, part, entity, tracked)) {
			Emit(session, id, part, frame);
		}
	}
}

bool Sends(const flecs::world& world, const ServerReplication::Replica& replica) {
	if (replica.gone || !world.is_alive(replica.entity)) {
		return false;
	}
	const flecs::entity entity = world.entity(replica.entity);
	return entity.has<Replicated>() && !entity.has(flecs::Disabled);
}

// Once a Tick, so that a value changed in one and changed back in the next is two changes.
void TrackOrdered(const flecs::world& world) {
	Session& session = SessionOf(world);
	if (session.authority.replicas.empty() || !AnyOrderedType(world)) {
		return;
	}
	const std::vector<PartId>& ordered = OrderedParts(world);
	for (auto& [id, replica] : session.authority.replicas) {
		if (!Sends(world, replica)) {
			continue;
		}
		const bool has = Has(session, id);
		for (const PartId part : ordered) {
			// Delta functions are called with no one to tell too, so that what they remember doesn't pile up.
			if (has || MarkedAt(world, part).type.write) {
				Update(world, session, id, replica, world.entity(replica.entity), part);
			}
		}
	}
}

// What brings a Client that has the entity to the state of one Ordered component, or nothing where it has nothing to be
// told.
std::shared_ptr<const Bytes> OrderedState(
	const flecs::world& world,
	const Session& session,
	const NetworkId id,
	ServerReplication::Replica& replica,
	const PartId part
) {
	const auto tracked = replica.ordered.find(part);
	if (tracked != replica.ordered.end() && tracked->second.present) {
		return WholeFrame(world, session, id, part, world.entity(replica.entity), tracked->second);
	}
	// Its prefab or Level gave the Client one that the Server has taken off since.
	if (replica.had.contains(MarkedAt(world, part).type.type)) {
		return std::make_shared<const Bytes>(ChangeFrame(id, part, ChangeKind::Removed, {}));
	}
	return nullptr;
}

// ── a Remote Client ──────────────────────────────────────────────────────────

// Runs in its turn among the Messages, and is merged before the next, so an observer sees every change.
void Apply(
	const flecs::world& world,
	const flecs::world& stage,
	const NetworkId id,
	const PartId part,
	const ChangeKind kind,
	const std::shared_ptr<void>& value,
	const Bytes& bytes
) {
	ClientReplication& client = SessionOf(world).replicas;
	const auto found = client.entities.find(id);
	if (!client.refused.empty() || found == client.entities.end() || !world.is_alive(found->second)) {
		return;
	}
	const MarkedType& marked = MarkedAt(world, part);
	const flecs::id_t type = marked.type.type;
	const flecs::entity entity = world.entity(found->second);
	if (kind == ChangeKind::Whole) {
		// One that names entities is decoded now, when what came before it has arrived.
		if (marked.entities) {
			SetLinked(world, stage, client, id, found->second, part, bytes);
		}
		else {
			marked.type.set(stage.entity(found->second), value.get());
		}
		return;
	}
	// A type's own change can't be filled in later, and what it was whole is no longer what it holds.
	Unlink(client, id, part);
	// An inherited one is the prefab's; and without its own the game here has taken it off, so there is nothing to change.
	if (!entity.owns(type)) {
		return;
	}
	if (kind == ChangeKind::Removed) {
		stage.entity(found->second).remove(type);
	}
	else if (marked.type.apply(ecs_get_mut_id(world, entity, type), bytes)) {
		stage.entity(found->second).modified(type);
	}
	else {
		client.refused = "a change to " + marked.name + " from the Server was refused";
	}
}

} // namespace

void RegisterOrdered(const flecs::world& world) {
	// In the Tick's last phase, after what changes the simulation.
	world.system("NetworkTrackOrdered")
		.kind(flecs::PostFrame)
		.run([](flecs::iter& it) {
			TrackOrdered(it.world());
			while (it.next()) {}
		})
		.add<ecs::FixedStep>()
		.add<ecs::ServerOnly>();
}

void UpdateOrdered(
	const flecs::world& world,
	Session& session,
	const NetworkId id,
	ServerReplication::Replica& replica
) {
	if (!AnyOrderedType(world) || !Sends(world, replica)) {
		return;
	}
	for (const PartId part : OrderedParts(world)) {
		Update(world, session, id, replica, world.entity(replica.entity), part);
	}
}

void QueueOrderedWhole(
	const flecs::world& world,
	Session& session,
	const NetworkId id,
	ServerReplication::Replica& replica,
	Peer& peer,
	const ConnectionId connection
) {
	if (!AnyOrderedType(world) || !Sends(world, replica)) {
		return;
	}
	for (const PartId part : OrderedParts(world)) {
		const auto frame = OrderedState(world, session, id, replica, part);
		if (!frame) {
			continue;
		}
		const Outgoing outgoing{.shared = frame, .about = static_cast<std::uint32_t>(id), .part = part};
		if (const auto own = ChangeFor(world, session, peer.replication, outgoing)) {
			QueueReliable(world, peer, connection, *own, outgoing.about, part);
		}
	}
}

std::optional<std::vector<std::byte>>
ChangeFor(const flecs::world& world, Session& session, PeerReplication& peer, const Outgoing& outgoing) {
	const Bytes& frame = outgoing.shared ? *outgoing.shared : outgoing.frame;
	const auto id = static_cast<NetworkId>(outgoing.about);
	const PartId part = outgoing.part;
	const MarkedType& marked = MarkedAt(world, part);
	if (!marked.ownerOnly && (!marked.entities || peer.hidden.empty())) {
		return frame;
	}
	const auto replica = session.authority.replicas.find(id);
	if (replica == session.authority.replicas.end()) {
		return std::nullopt;
	}
	const auto kind = static_cast<ChangeKind>(frame[kChangeHeader - 1]);
	if (marked.ownerOnly) {
		if (!peer.owned.contains(id)) {
			return std::nullopt;
		}
		// Kept once noted, a removal too: one still queued may be dropped, and the Client has it until one arrives.
		if (kind != ChangeKind::Removed) {
			peer.given.insert({replica->second.entity, part});
		}
	}
	// A delta's bytes are the game's own, and aren't looked into.
	if (!marked.entities || peer.hidden.empty() || kind != ChangeKind::Whole) {
		return frame;
	}
	const PartType& type = PartTypes(world)[part];
	const bool json = session.encoding == MessageEncoding::Json;
	const std::span<const std::byte> value = std::span{frame}.subspan(kChangeHeader);
	std::optional<Bytes> read;
	if (json) {
		const auto parsed = ParseJson(value);
		read = parsed ? type.fromJson(world, *parsed) : std::nullopt;
		if (!read) {
			return std::nullopt;
		}
	}
	const auto masked = MaskHidden(world, marked, read ? std::span<const std::byte>{*read} : value, peer.hidden);
	if (!masked) {
		return frame;
	}
	return ChangeFrame(id, part, ChangeKind::Whole, json ? DumpJson(type.toJson(world, *masked)) : *masked);
}

std::vector<std::byte> RemovedFrame(const NetworkId id, const PartId part) {
	return ChangeFrame(id, part, ChangeKind::Removed, {});
}

void ResendOrdered(
	const flecs::world& world,
	Session& session,
	const NetworkId id,
	ServerReplication::Replica& replica,
	const PartId part,
	const Peer& peer,
	const ConnectionId connection
) {
	if (!Sends(world, replica)) {
		return;
	}
	if (const auto frame = OrderedState(world, session, id, replica, part)) {
		session.outbox.push_back({
			.transport = peer.transport,
			.connection = connection,
			.shared = frame,
			.about = static_cast<std::uint32_t>(id),
			.part = part,
		});
	}
}

bool NamesAny(
	const flecs::world& world,
	const Session& session,
	const ServerReplication::Replica& replica,
	const PartId part,
	const std::set<NetworkId>& ids
) {
	const MarkedType& marked = MarkedAt(world, part);
	const auto tracked = replica.ordered.find(part);
	if (!marked.entities || tracked == replica.ordered.end() || !tracked->second.present || !Sends(world, replica)) {
		return false;
	}
	std::vector<std::pair<flecs::entity_t, std::uint32_t>> names;
	// A type with delta functions keeps no record of what its whole value names.
	if (marked.type.write) {
		EncodeMarked(
			world,
			marked,
			ecs_get_id(world, world.entity(replica.entity), marked.type.type),
			ServerCodec(world, session.authority, &names)
		);
	}
	return std::ranges::any_of(marked.type.write ? names : tracked->second.names, [&ids](const auto& named) {
		return ids.contains(static_cast<NetworkId>(named.second));
	});
}

std::optional<std::string> ReceiveChange(const flecs::world& world, std::span<const std::byte> body) {
	const std::string bad = "a change from the Server doesn't decode";
	Session& session = SessionOf(world);
	const auto id = TakeUint32(body);
	const auto part = TakeUint32(body);
	if (!part || body.empty() || *part < kFirstComponentPart || *part >= PartTypes(world).size()) {
		return bad;
	}
	const auto kind = static_cast<ChangeKind>(body.front());
	body = body.subspan(1);
	// Only the removal of an owner-only Latest component comes as a change.
	if (kind != ChangeKind::Removed && (!AnyOrderedType(world) || !std::ranges::contains(OrderedParts(world), *part))) {
		return bad;
	}
	const MarkedType& marked = MarkedAt(world, *part);
	const bool known = session.replicas.known.contains(static_cast<NetworkId>(*id));

	std::shared_ptr<void> value;
	Bytes delta;
	if (kind == ChangeKind::Whole) {
		std::optional<Bytes> read;
		if (session.encoding == MessageEncoding::Json && !marked.tag) {
			const auto json = ParseJson(body);
			read = json ? PartTypes(world)[*part].fromJson(world, *json) : std::nullopt;
			if (!read) {
				return bad;
			}
		}
		const std::span<const std::byte> whole = read ? std::span<const std::byte>{*read} : body;
		value = DecodeMarked(world, marked, whole);
		if (!value) {
			return bad;
		}
		if (marked.entities) {
			delta.assign(whole.begin(), whole.end());
		}
	}
	else if (kind == ChangeKind::Delta && marked.type.apply) {
		delta.assign(body.begin(), body.end());
	}
	else if (kind != ChangeKind::Removed || !body.empty()) {
		return bad;
	}
	// For an entity that was released, or that was never named here.
	if (!known) {
		return std::nullopt;
	}
	world.get_mut<MessageState>().pending.push_back({
		.remote = true,
		.apply =
			[id = static_cast<NetworkId>(*id), part = *part, kind, value = std::move(value), delta = std::move(delta)](
				const flecs::world& real,
				flecs::world& stage
			) { Apply(real, stage, id, part, kind, value, delta); },
	});
	return std::nullopt;
}

} // namespace engine::networking
