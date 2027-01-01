#pragma once

// Internal to the networking module: the Message registry, the queue handlers are run from, and one Message's bytes.

#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <flecs.h>

#include "messages.hpp"
#include "value_codec.hpp"

namespace engine::networking {

struct RegisteredMessage {
	std::string name; // the type's full Flecs path
	detail::MessageType type;
};

// A Message waiting for the next Tick.
struct PendingMessage {
	std::shared_ptr<const RegisteredMessage> message;
	bool toServer{false};
	// It came over a Transport. One that didn't is the Local Client's.
	bool remote{false};
	flecs::entity_t client{0}; // the sending Client entity, for a remote one to the Server
	std::shared_ptr<const void> value;
	NetworkId targetId{NetworkId::None};
	flecs::entity_t targetEntity{0};
	// Set in place of `message` for a Spawn or Destroy from the Server, which waits in the same queue so that it keeps
	// its order with the Messages around it. `world` is the real world, and changes go through `stage`.
	std::function<void(const flecs::world& world, flecs::world& stage)> apply;
};

// Singleton.
struct MessageState {
	// In registration order until the first use, then sorted by name: a type's id on the wire is its index, so it
	// doesn't depend on the order a build registered in.
	std::vector<std::shared_ptr<const RegisteredMessage>> types;
	bool sealed{false};
	std::vector<PendingMessage> pending;
	flecs::entity_t localClient{0}; // 0 until the Local Client is created
};

// The module's setup: the state singleton and the systems that create the Local Client and run handlers.
void RegisterMessaging(const flecs::world& world);

// One Message as it travels: its type, its target and its body.
struct DecodedMessage {
	std::shared_ptr<const RegisteredMessage> message;
	NetworkId target{NetworkId::None};
	std::shared_ptr<void> value;
};

// `type` is the component id of a registered Message type, and `value` points at one. Seals the registry.
std::expected<std::vector<std::byte>, std::string> EncodeMessage(
	const flecs::world& world,
	MessageEncoding encoding,
	flecs::entity_t type,
	NetworkId target,
	const void* value
);

// Reads what EncodeMessage wrote, from any bytes at all. The value is filled only if all of it decoded. Seals the
// registry.
std::expected<DecodedMessage, std::string>
DecodeMessage(const flecs::world& world, MessageEncoding encoding, std::span<const std::byte> bytes);

// Queues the Message in `bytes` that arrived over a Transport, for the next Tick. The error is why it doesn't decode.
std::optional<std::string> QueueReceived(
	const flecs::world& world,
	MessageEncoding encoding,
	std::span<const std::byte> bytes,
	bool toServer,
	flecs::entity_t client
);

// Creates the Local Client if there is none and the settings ask for one.
void CreateLocalClient(const flecs::world& world);

// Drops the Messages waiting that came over a Transport, for a world that has left its Session.
void DropReceived(const flecs::world& world);

// Destroys the Local Client and drops the Messages waiting to and from it, for a world that becomes a Remote Client.
void RemoveLocalClient(const flecs::world& world);

// Adds every Message type, sorted, with its fields. Seals the registry.
void HashMessageTypes(const flecs::world& world, Fingerprint& fingerprint);

} // namespace engine::networking
