#pragma once

// Internal to the networking module: what each Client may be sent of a Server's replicas, and what it owns.
//
// An entity under a Replicated Entity follows it, and one bound by a path follows its anchor, without which it can't be
// bound. So the filter is asked only about those with no Replicated Entity above them, and hiding spreads down from
// there. Nothing hides a Client's controlled entity, what is above it, or their anchors.
//
// A destroyed entity can't be asked about. That one of the Level is gone is told to every Client, hidden or not, unless
// what brought it is hidden. One that was spawned is remembered only for what it brought and has been moved away, so it
// is hidden where all of that is; what was bound from it is kept from later joiners if it was hidden from any Client as
// it was destroyed (`secret`).

#include <set>
#include <unordered_map>
#include <vector>

#include <flecs.h>

#include "replicated_components.hpp"
#include "replication_state.hpp"

namespace engine::networking {

// One Client's.
struct Sight {
	std::set<NetworkId> hidden;
	// Those at or under the entity it controls.
	std::set<NetworkId> owned;
};

// A Server's replicas as they stand, read once for every Client.
class Sights {
public:
	Sights(const flecs::world& world, const ServerReplication& server);

	// What `client` may see now. `was` is what was hidden from it before, which holds for an entity just destroyed, as
	// there is no longer anything to ask about. `owners` says whether `owned` is wanted.
	[[nodiscard]] Sight
	Of(flecs::entity client, const ReplicationFilter& filter, const std::set<NetworkId>& was, bool owners) const;

private:
	struct Node {
		NetworkId id{NetworkId::None};
		flecs::entity_t entity{0}; // 0 for one destroyed
		bool root{false};          // no Replicated Entity is above it, so the filter is asked
		bool gone{false};          // destroyed, and a tombstone already
		bool spawned{false};       // a Client makes it from a prefab, rather than having it already
		bool secret{false};
	};

	const flecs::world& world_;
	const ServerReplication& server_;
	std::vector<Node> nodes_;
	// What follows each: its children and what is bound from it.
	std::unordered_map<NetworkId, std::vector<NetworkId>> followers_;
};

} // namespace engine::networking
