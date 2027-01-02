#pragma once

// Replicated Components: component types a game marks so their values reach Remote Clients.

#include <concepts>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include <flecs.h>

#include "engine/ecs/registration.hpp"
#include "engine/spatial/spatial_components.hpp"
#include "networking_components.hpp"

namespace engine::networking {

// How a Replicated Component's changes reach a Client.
enum class Delivery : int {
	Latest, // the newest value, unreliably: one it was changed to and from in between may be skipped
	// Every change, reliably and in order, however large the value is. A change is what differs from one Tick to the next.
	Ordered,
};

// How a Replicated Component type is sent.
struct ReplicationOptions {
	Delivery delivery{Delivery::Latest};
	// Sent only to the Client controlling the entity, or one above it in the parent chain, and removed from that
	// Client's copy when it stops being either. A Client that has never been the owner is sent nothing of it, and keeps
	// whatever its own prefab or Level file gives.
	bool ownerOnly{false};
};

// Says whether `client`, a Client entity, may be sent `candidate`, a Replicated Entity with no Replicated Entity above
// it: those under another follow it. The Server asks for every Client and candidate each Frame it hosts, so it must be
// cheap, and it must not change the world.
using ReplicationFilter = std::function<bool(const flecs::world& world, flecs::entity client, flecs::entity candidate)>;

// Sets this Server's filter, or with an empty one removes it, so everything is sent. A Client's controlled entity, with
// what is above it, is always sent. The Local Client is never asked about: it plays in the Server's own world. It lives
// as long as the world, so it must not hold anything a Scene unloads.
void SetReplicationFilter(const flecs::world& world, ReplicationFilter filter);

// What a DeltaFunctions::write says of a component.
enum class DeltaResult : int {
	Nothing, // it hasn't changed since the last call
	Change,  // what changed has been appended
	// Send all of it: it has never been written, as one newly set, or more has changed than is worth describing.
	Whole,
};

// Optional functions of an Ordered type that send what changed in a large value instead of all of it. What has changed
// since the last call is the component's own to remember, in fields that aren't reflected.
template<typename T>
struct DeltaFunctions {
	// Appends to `out` what changed since this component was last written, and remembers that it has been. Called once a
	// Tick on the Server for each Replicated Entity that owns the component, and again before all of it is sent to a
	// Client, so returning Nothing must be cheap. It may change `value` but not the world.
	std::function<DeltaResult(T& value, std::vector<std::byte>& out)> write;
	// Applies to a Client's copy what `write` appended. False for bytes it can't have written, which ends the Session:
	// they come from a peer, so check them.
	std::function<bool(T& value, std::span<const std::byte> change)> apply;
};

namespace detail {

// A marked component type with its C++ type erased.
struct ReplicatedType {
	flecs::entity_t type{0};
	std::shared_ptr<void> (*create)(){nullptr};             // a default-constructed value
	void (*set)(flecs::entity, const void* value){nullptr}; // sets the component, or adds it when it is a tag
	std::shared_ptr<void> (*clone)(const void* value){nullptr};
	bool (*equals)(const void* a, const void* b){nullptr}; // null for a type without ==
	// A type's DeltaFunctions, both empty without them.
	std::function<DeltaResult(void*, std::vector<std::byte>&)> write;
	std::function<bool(void*, std::span<const std::byte>)> apply;
	bool deltas{false}; // DeltaFunctions were given, whole or not
};

std::expected<void, std::string>
AddReplicatedType(const flecs::world& world, ReplicatedType type, const ReplicationOptions& options);

template<typename T>
ReplicatedType MakeReplicatedType(const flecs::world& world) {
	ReplicatedType type;
	type.type = ecs::IsRegistered<T>(world) ? static_cast<flecs::entity_t>(world.id<T>()) : 0;
	type.create = [] { return std::shared_ptr<void>(std::make_shared<T>()); };
	type.set = [](const flecs::entity entity, [[maybe_unused]] const void* value) {
		if constexpr (std::is_empty_v<T>) {
			entity.add<T>();
		}
		else {
			entity.set<T>(*static_cast<const T*>(value));
		}
	};
	type.clone = [](const void* value) {
		return std::shared_ptr<void>(std::make_shared<T>(*static_cast<const T*>(value)));
	};
	if constexpr (std::equality_comparable<T>) {
		type.equals = [](const void* a, const void* b) {
			return static_cast<bool>(*static_cast<const T*>(a) == *static_cast<const T*>(b));
		};
	}
	return type;
}

} // namespace detail

// Marks T, so a Replicated Entity that has it has it on every Remote Client too, with the same value. Call once per
// type, in every role, before a Host or Join (a module constructor is the place), with the `networking` module imported
// and T registered and reflected:
//
//   world.component<Health>().member(&Health::value, "value");
//   networking::RegisterReplicated<Health>(world);
//
// Only T's reflected fields cross the network; a tag's presence is its value. An error (also logged) names a field that
// can't be sent, as for a Message.
//
// An Ordered type is compared once a Tick, with == where T has it, which must then compare every reflected field, and
// otherwise by encoding it. Give a large one == or DeltaFunctions.
template<typename T>
	requires std::default_initializable<T> && std::copy_constructible<T>
std::expected<void, std::string> RegisterReplicated(const flecs::world& world, const ReplicationOptions& options = {}) {
	return detail::AddReplicatedType(world, detail::MakeReplicatedType<T>(world), options);
}

// As above, for an Ordered type that sends what changed with its own functions. Both are needed. The whole value still
// crosses as its reflected fields, to a Client that doesn't have it yet:
//
//   networking::RegisterReplicated<Ledger>(world, {.delivery = networking::Delivery::Ordered},
//       {.write = WriteNewEntries, .apply = AppendEntries});
template<typename T>
	requires std::default_initializable<T> && std::copy_constructible<T> && (!std::is_empty_v<T>)
std::expected<void, std::string>
RegisterReplicated(const flecs::world& world, const ReplicationOptions& options, DeltaFunctions<T> delta) {
	detail::ReplicatedType type = detail::MakeReplicatedType<T>(world);
	type.deltas = true;
	if (delta.write && delta.apply) {
		type.write = [write = std::move(delta.write)](void* value, std::vector<std::byte>& out) {
			return write(*static_cast<T*>(value), out);
		};
		type.apply = [apply = std::move(delta.apply)](void* value, const std::span<const std::byte> change) {
			return apply(*static_cast<T*>(value), change);
		};
	}
	return detail::AddReplicatedType(world, std::move(type), options);
}

// In a Server's world: `entity`'s latest move was a Teleport, which Clients show as a jump and never a slide. Call it
// whenever the game moves a replicated entity somewhere it didn't travel to.
void MarkTeleport(flecs::entity entity);

// In a Remote Client's world: where `entity` is shown at `serverTick`, as its transform under the parent it has now.
// What is drawn is this at PlaybackClock::tick, and a Tick writes this at its own time, for collision. Nothing for an
// entity that isn't interpolated, or whose state doesn't reach that far back.
[[nodiscard]] std::optional<spatial::Transform> InterpolatedPose(flecs::entity entity, double serverTick);

} // namespace engine::networking
