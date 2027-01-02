#pragma once

// Internal to the networking module: what replication remembers, on each side. Everything a Client can make the Server
// hold is bounded.

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include <flecs.h>

#include "interpolation.hpp"
#include "latest_state.hpp"
#include "movement.hpp"
#include "split.hpp"

namespace engine::networking {

// The sends a Server remembers for each Client. A Client further behind than this gets a Full Sync.
inline constexpr std::size_t kSendHistory = 32;

// The state as of one send.
struct SentState {
	std::uint32_t tick{0};
	std::shared_ptr<const LatestState> state; // shared by the Clients of one send
	// What this Client got otherwise than `state` has it, sorted by id: nothing of the entity, or other parts.
	std::vector<std::pair<NetworkId, std::optional<Parts>>> own;

	// The parts this Client got of `id`, where `shared` are the ones `state` holds. Null for nothing.
	[[nodiscard]] const Parts* As(const NetworkId id, const Parts& shared) const {
		const auto at = std::ranges::lower_bound(own, id, {}, [](const auto& entry) { return entry.first; });
		if (at == own.end() || at->first != id) {
			return &shared;
		}
		return at->second ? &*at->second : nullptr;
	}
};

// What a Server last found of one Ordered component of a replica.
struct TrackedComponent {
	bool present{false};
	std::shared_ptr<const void> value; // a copy, compared with == where the type has it
	std::vector<std::byte> bytes;      // its binary encoding, for a type without delta functions
	// The frame that sends all of it, made when first needed and shared between Clients.
	std::shared_ptr<const std::vector<std::byte>> frame;
	// The entities its fields named as they were last encoded, and the Network Id each went as.
	std::vector<std::pair<flecs::entity_t, std::uint32_t>> names;
	// For a type with delta functions: all of it couldn't be sent, so no change may follow until it has been.
	bool wholeOwed{false};
};

// A Server's replicated entities.
struct ServerReplication {
	struct Replica {
		flecs::entity_t entity{0};
		// One a Client spawns has a prefab, its full path. One a Client already has is bound by `path`, from the
		// world's root or from the `anchor` entity that brought it.
		std::string prefab;
		std::string path;
		NetworkId anchor{NetworkId::None};
		bool level{false};    // part of the Level, so a Level change ends it
		bool gone{false};     // bound, and destroyed since: a Client that binds it now destroys it
		bool replaced{false}; // another has its path now, so a Client's entity there is to stay
		// It was hidden from some Client as it was destroyed, so no Client that joins later is told. Never one of the
		// Level, which every Client has and is to lose.
		bool secret{false};
		std::set<flecs::entity_t> had; // the components it has had, whose removal is sent
		// The parent a Client has it under as it comes by it: 0 for one it spawns.
		flecs::entity_t home{0};
		bool moved{false};         // it has been placed away from there
		std::set<NetworkId> under; // the replicas a Client may have it below, whose destruction must not take it
		std::map<PartId, TrackedComponent> ordered;
	};
	// What the next replica of an entity that was dropped while alive must still know of the last.
	struct Released {
		std::set<flecs::entity_t> had;
		std::vector<std::string> gone; // the paths under it of those destroyed
		std::string prefab;            // of one that was spawned, which it still is wherever it has been moved since
		// For one bound by a path, which Clients have where they first bound it, however it has been moved since. `anchor`
		// is the entity that brought it, 0 for one of the Level's own.
		std::string path;
		flecs::entity_t anchor{0};
		flecs::entity_t home{0};
	};
	std::map<NetworkId, Replica> replicas;
	// Of those bound by a path, the newest under each anchor and path.
	std::map<std::pair<NetworkId, std::string>, NetworkId> named;
	std::unordered_map<flecs::entity_t, Released> released;
	// Still names an entity that has just been destroyed, so a Message addressed to it before then can be sent.
	std::unordered_map<flecs::entity_t, NetworkId> ids;
	std::uint32_t lastId{0}; // never goes back, so no id is reused
	std::uint32_t nextSendTick{0};
	std::set<std::pair<NetworkId, PartId>> tooLarge; // reported, once each
};

// The send intervals with nothing to tell a Client that it is told of, so that one lost doesn't matter.
inline constexpr int kQuietMarks = 3;

// The Network Id a Server's entity goes by, or None for one that isn't replicated.
inline NetworkId ServerIdOf(const flecs::world& world, const ServerReplication& server, const flecs::entity_t entity) {
	if (entity == 0 || !world.is_alive(entity)) {
		return NetworkId::None;
	}
	const auto found = server.ids.find(entity);
	return found == server.ids.end() ? NetworkId::None : found->second;
}

// What a Server knows of one Client.
struct PeerReplication {
	std::set<NetworkId> spawned; // the entities it has been sent, or has queued for it, and not told to destroy
	std::set<NetworkId> unheard; // of those, the ones whose Spawn or Bind it hasn't reported receiving
	std::deque<SentState> history;
	std::uint32_t confirmed{0}; // the Tick of the newest send it confirmed; 0 is none
	// Where a send's budget for entities the Baseline lacks last ran out, and the next one's starts.
	NetworkId nextNew{NetworkId::None};
	// The Tick of the last send interval at which it had nothing to be told, and how many there have been in a row.
	std::uint32_t quietTick{0};
	int quietRun{0};
	// Those told, on the reliable Lane, of a new place outside their state, by the Tick: a Baseline from no later than
	// that doesn't say what the Client shows.
	std::map<NetworkId, std::uint32_t> detached;

	// What it may not be sent, and what it owns, as of the last time the Server looked (visibility.hpp).
	std::set<NetworkId> hidden;
	std::set<NetworkId> owned;
	// The owner-only components it has been given, by entity and PartId, to be taken back.
	std::set<std::pair<flecs::entity_t, PartId>> given;
	// The Tick each entity it had was last hidden from it, which its next showing's Spawn or Bind carries: state from
	// that Tick or before is of an earlier showing.
	std::map<NetworkId, std::uint32_t> hiddenAt;

	void ForgetSends() {
		history.clear();
		confirmed = 0;
	}
};

// The sends a Client puts together at once: as many as can overtake one another and still be confirmed.
inline constexpr std::size_t kOpenSends = 8;

// What a Remote Client holds of its Server's entities. Received state and what is written to the world are kept apart.
struct ClientReplication {
	// Named by a Spawn that has arrived and no Destroy since.
	std::set<NetworkId> known;
	// The Spawns and Binds of each that have arrived and aren't yet applied.
	std::map<NetworkId, std::uint32_t> arriving;
	// This world's entity for each, once spawned or bound. The game may have destroyed it.
	std::unordered_map<NetworkId, flecs::entity_t> entities;
	// Those named by a path rather than spawned, and of them those that are part of the Level.
	std::set<NetworkId> bound;
	std::set<NetworkId> boundInLevel;
	std::uint32_t levelNumber{0}; // of the Level the Server named last
	// The anchors and paths this world had nothing to bind to, reported once each.
	std::set<std::pair<NetworkId, std::string>> unbound;
	// What networking last wrote to each.
	std::map<NetworkId, Parts> shown;

	// The parent each bound entity had as it was bound, where it had one.
	std::unordered_map<NetworkId, flecs::entity_t> homes;
	// What has been bound by each anchor and path, and the parent it had then. Kept when its id is forgotten: one
	// released and bound again may have moved since, and no path would lead to it.
	struct Bound {
		flecs::entity_t entity{0};
		flecs::entity_t home{0};
	};
	std::map<std::pair<NetworkId, std::string>, Bound> boundAt;
	// Those of them the Server has had destroyed here, which can be made again from their prefab.
	std::set<std::pair<NetworkId, std::string>> taken;
	// Where the Server's word has put each that it has ever moved.
	std::map<NetworkId, Placement> placed;
	// Those under another replica's entity, whose bodies are kept with it.
	std::set<NetworkId> attached;
	std::set<NetworkId> cycles; // reported, once each
	DisplacedNames names;

	// A component's bytes, for the types with entity fields, and the ids they name.
	struct Link {
		std::vector<std::byte> bytes;
		std::set<NetworkId> names;
	};
	std::map<std::pair<NetworkId, PartId>, Link> links;
	std::map<NetworkId, std::set<std::pair<NetworkId, PartId>>> namedBy;

	// The sends applied whole, which later ones are deltas against.
	std::deque<SentState> history;
	// The Messages of the sends not yet whole, by Tick. A send is kept only to decide whether to confirm it: what each
	// Message says is applied to `received` as it arrives.
	struct Assembly {
		std::uint32_t baseline{0};
		std::uint32_t count{0};
		std::map<std::uint32_t, std::vector<EntityChange>> parts;
	};
	std::map<std::uint32_t, Assembly> assemblies;
	std::uint32_t wholeTick{0}; // of the newest send applied whole; nothing older is of any use
	std::uint32_t toConfirm{0}; // 0 is nothing to confirm

	// The newest state of each entity that has arrived, and the Tick of the send that brought it.
	LatestState received;
	std::map<NetworkId, std::uint32_t> receivedTick;
	bool unwritten{false}; // `received` has changed since it was last written to the world

	// What is shown is drawn from these.
	std::map<NetworkId, Track> tracks;
	ClockState clock;
	// The newest Tick at which all that hadn't been sent is known to have been as last sent.
	std::uint32_t unchangedTick{0};

	Joiner pieces;       // the frames partly received
	std::string refused; // why a change couldn't be applied, which ends the Session
};

} // namespace engine::networking
