#pragma once

// Internal to the networking module: what replication remembers, on each side. Everything a Client can make the Server
// hold is bounded.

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

#include "latest_state.hpp"
#include "split.hpp"

namespace engine::networking {

// The sends a Server remembers for each Client. A Client further behind than this gets a Full Sync.
inline constexpr std::size_t kSendHistory = 32;

// The state as of one send.
struct SentState {
	std::uint32_t tick{0};
	std::shared_ptr<const LatestState> state; // shared between the Clients that were sent the same
};

// What a Server last found of one Ordered component of a replica.
struct TrackedComponent {
	bool present{false};
	std::shared_ptr<const void> value; // a copy, compared with == where the type has it
	std::vector<std::byte> bytes;      // its binary encoding, for a type without delta functions
	// The frame that sends all of it, made when first needed and shared between Clients.
	std::shared_ptr<const std::vector<std::byte>> frame;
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
		bool level{false};             // part of the Level, so a Level change ends it
		bool gone{false};              // bound, and destroyed since: a Client that binds it now destroys it
		bool replaced{false};          // another has its path now, so a Client's entity there is to stay
		std::set<flecs::entity_t> had; // the components it has had, whose removal is sent
		std::map<PartId, TrackedComponent> ordered;
	};
	// What the next replica of an entity that was dropped while alive must still know of the last.
	struct Released {
		std::set<flecs::entity_t> had;
		std::vector<std::string> gone; // the paths under it of those destroyed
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

// What a Server knows of one Client.
struct PeerReplication {
	std::set<NetworkId> spawned; // the entities it has been sent, or has queued for it, and not told to destroy
	std::set<NetworkId> unheard; // of those, the ones whose Spawn or Bind it hasn't reported receiving
	std::deque<SentState> history;
	std::uint32_t confirmed{0}; // the Tick of the newest send it confirmed; 0 is none
	// Where a send's budget for entities the Baseline lacks last ran out, and the next one's starts.
	NetworkId nextNew{NetworkId::None};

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

	Joiner pieces;       // the frames partly received
	std::string refused; // why a change couldn't be applied, which ends the Session
};

} // namespace engine::networking
