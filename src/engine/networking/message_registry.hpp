#pragma once

// Internal to the networking module: the Message registry, the queue handlers are run from, and one Message's bytes.

#include <cstddef>
#include <expected>
#include <memory>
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
	std::shared_ptr<const void> value;
	NetworkId targetId{NetworkId::None};
	flecs::entity_t targetEntity{0};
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

} // namespace engine::networking
