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

namespace engine::networking {

// The sends a Server remembers for each Client. A Client further behind than this gets a Full Sync.
inline constexpr std::size_t kSendHistory = 32;

// The state as of one send.
struct SentState {
	std::uint32_t tick{0};
	std::shared_ptr<const LatestState> state; // shared between the Clients that were sent the same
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
		std::set<flecs::entity_t> had; // the components it has had, whose removal is sent
	};
	std::map<NetworkId, Replica> replicas;
	// Still names an entity that has just been destroyed, so a Message addressed to it before then can be sent.
	std::unordered_map<flecs::entity_t, NetworkId> ids;
	std::uint32_t lastId{0}; // never goes back, so no id is reused
	std::uint32_t nextSendTick{0};
	std::set<std::pair<NetworkId, PartId>> tooLarge; // reported, once each
};

// What a Server knows of one Client.
struct PeerReplication {
	std::set<NetworkId> spawned; // the entities it has been sent and not told to destroy
	std::deque<SentState> history;
	std::uint32_t confirmed{0}; // the Tick of the newest send it confirmed; 0 is none

	void ForgetSends() {
		history.clear();
		confirmed = 0;
	}
};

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
	// What networking last wrote to each.
	std::map<NetworkId, Parts> shown;

	// The sends applied whole, which later ones are deltas against.
	std::deque<SentState> history;
	// The parts of the send being put together.
	struct Assembly {
		std::uint32_t tick{0};
		std::uint32_t baseline{0};
		std::uint32_t count{0};
		std::map<std::uint32_t, std::vector<EntityChange>> parts;
	} assembly;
	std::uint32_t newestTick{0};
	std::uint32_t toConfirm{0}; // 0 is nothing to confirm

	LatestState received;
	bool unwritten{false}; // `received` has changed since it was last written to the world
};

} // namespace engine::networking
