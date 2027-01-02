#pragma once

// Replicated Components: component types a game marks so their values reach Remote Clients.

#include <concepts>
#include <expected>
#include <memory>
#include <string>
#include <type_traits>

#include <flecs.h>

#include "engine/ecs/registration.hpp"
#include "networking_components.hpp"

namespace engine::networking {

// How a Replicated Component's changes reach a Client.
enum class Delivery : int {
	Latest, // the newest value, unreliably: one it was changed to and from in between may be skipped
};

// How a Replicated Component type is sent.
struct ReplicationOptions {
	Delivery delivery{Delivery::Latest};
};

namespace detail {

// A marked component type with its C++ type erased.
struct ReplicatedType {
	flecs::entity_t type{0};
	std::shared_ptr<void> (*create)(){nullptr};             // a default-constructed value
	void (*set)(flecs::entity, const void* value){nullptr}; // sets the component, or adds it when it is a tag
};

std::expected<void, std::string>
AddReplicatedType(const flecs::world& world, ReplicatedType type, const ReplicationOptions& options);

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
template<typename T>
	requires std::default_initializable<T> && std::copy_constructible<T>
std::expected<void, std::string> RegisterReplicated(const flecs::world& world, const ReplicationOptions& options = {}) {
	detail::ReplicatedType type;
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
	return detail::AddReplicatedType(world, type, options);
}

} // namespace engine::networking
