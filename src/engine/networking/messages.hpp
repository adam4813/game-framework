#pragma once

// Messages: reflected structs a game sends between Clients and the Server, handled by type.

#include <concepts>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include <flecs.h>

#include "engine/ecs/registration.hpp"
#include "networking_components.hpp"

namespace engine::networking {

// The replicated entity a Message is addressed to, if any.
struct MessageTarget {
	MessageTarget() = default;
	MessageTarget(const flecs::entity target) : entity(target) {}
	MessageTarget(const NetworkId target) : id(target) {}

	NetworkId id{NetworkId::None};
	// The replicated entity in this world; a handler gets both. Empty when there is no target: a Message whose target
	// this world can't resolve is dropped.
	flecs::entity entity;
};

// What a world does when a Message of type T arrives. Either may be left empty.
//
// A handler runs at the start of a Tick, on the main thread, in the order the Messages were received. It may spawn,
// change, destroy and send through `world` and the entities it is given, as a system does: the changes apply when it
// returns, before the next handler runs. None runs while an offline game is paused.
template<typename T>
struct MessageHandlers {
	// A Client sent this to the Server. `client` is its Client entity.
	std::function<void(const flecs::world& world, flecs::entity client, const T& message, const MessageTarget& target)>
		onServer;
	// The Server sent this to a Client: the Local Client, or a Remote Client's own world.
	std::function<void(const flecs::world& world, const T& message, const MessageTarget& target)> onClient;
};

namespace detail {

// A registered Message type with its handlers, its value type erased.
struct MessageType {
	flecs::entity_t type{0};
	std::shared_ptr<void> (*create)(){nullptr}; // a default-constructed value
	std::function<void(const flecs::world&, flecs::entity, const void*, const MessageTarget&)> onServer;
	std::function<void(const flecs::world&, const void*, const MessageTarget&)> onClient;
};

enum class Recipient : int { Server, OneClient, AllClients };

std::expected<void, std::string> AddMessageType(const flecs::world& world, MessageType type);

// `client` is the Client to send to, for Recipient::OneClient only. A `type` of 0 is a type that isn't registered.
void QueueMessage(
	const flecs::world& world,
	Recipient recipient,
	flecs::entity_t client,
	flecs::entity_t type,
	std::shared_ptr<const void> message,
	const MessageTarget& target
);

template<typename T>
flecs::entity_t ComponentId(const flecs::world& world) {
	return ecs::IsRegistered<T>(world) ? static_cast<flecs::entity_t>(world.id<T>()) : 0;
}

template<typename T>
void Queue(
	const flecs::world& world,
	const Recipient recipient,
	const flecs::entity_t client,
	const T& message,
	const MessageTarget& target
) {
	QueueMessage(world, recipient, client, ComponentId<T>(world), std::make_shared<const T>(message), target);
}

} // namespace detail

// Makes T a Message and sets this world's handlers for it. Call once per type, in every role, before anything is sent
// (a module constructor is the place), with the `networking` module imported and T registered and reflected:
//
//   world.component<Chat>().member(&Chat::text, "text");
//   networking::RegisterMessage<Chat>(world, {.onServer = OnChatFromClient, .onClient = ShowChat});
//
// Only T's reflected fields cross the network. Handlers live as long as the world, so they must not hold anything a
// Scene unloads. An error (also logged) names a field a Message can't carry: a type without reflection,
// flecs::entity, or a read-only container.
template<typename T>
	requires std::default_initializable<T> && std::copy_constructible<T>
std::expected<void, std::string> RegisterMessage(const flecs::world& world, MessageHandlers<T> handlers = {}) {
	detail::MessageType type;
	type.type = detail::ComponentId<T>(world);
	type.create = [] { return std::shared_ptr<void>(std::make_shared<T>()); };
	if (handlers.onServer) {
		type.onServer = [handler = std::move(handlers.onServer)](
							const flecs::world& w,
							const flecs::entity client,
							const void* message,
							const MessageTarget& target
						) { handler(w, client, *static_cast<const T*>(message), target); };
	}
	if (handlers.onClient) {
		type.onClient = [handler = std::move(
							 handlers.onClient
						 )](const flecs::world& w, const void* message, const MessageTarget& target) {
			handler(w, *static_cast<const T*>(message), target);
		};
	}
	return detail::AddMessageType(world, std::move(type));
}

// Sends a Message to the Server: a Command. In a Server's world it is from the Local Client.
template<typename T>
void SendToServer(const flecs::world& world, const T& message, const MessageTarget& target = {}) {
	detail::Queue(world, detail::Recipient::Server, 0, message, target);
}

// Sends a Message from the Server to the Client entity `client`.
template<typename T>
void SendToClient(const flecs::entity client, const T& message, const MessageTarget& target = {}) {
	detail::Queue(client.world(), detail::Recipient::OneClient, client.id(), message, target);
}

// Sends a Message from the Server to every Client, the Local Client included.
template<typename T>
void SendToAll(const flecs::world& world, const T& message, const MessageTarget& target = {}) {
	detail::Queue(world, detail::Recipient::AllClients, 0, message, target);
}

} // namespace engine::networking
