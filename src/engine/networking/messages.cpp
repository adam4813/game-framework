#include "message_registry.hpp"

#include <algorithm>
#include <format>
#include <limits>
#include <utility>

#include "engine/ecs/ecs.hpp"
#include "replication.hpp"
#include "session_state.hpp"

namespace engine::networking {

namespace {

// The registry, sorted on first use so ids don't depend on registration order.
MessageState& Sealed(const flecs::world& world) {
	auto& state = world.get_mut<MessageState>();
	if (!state.sealed) {
		std::ranges::sort(state.types, {}, [](const auto& message) { return message->name; });
		state.sealed = true;
	}
	return state;
}

std::shared_ptr<const RegisteredMessage> Find(const MessageState& state, const flecs::entity_t type) {
	const auto found = std::ranges::find(state.types, type, [](const auto& message) { return message->type.type; });
	return found == state.types.end() ? nullptr : *found;
}

// Runs the handler of every Message that was waiting when the Tick began; what a handler sends waits for the next one.
// `world` is the real world, and each handler works through `stage`, merged before the next one runs.
void DeliverMessages(const flecs::world& world, flecs::world stage) {
	if (world.get<MessageState>().pending.empty()) {
		return;
	}
	const std::vector<PendingMessage> batch = std::exchange(world.get_mut<MessageState>().pending, {});
	for (const PendingMessage& pending : batch) {
		if (pending.apply) {
			pending.apply(world, stage);
			stage.merge();
			continue;
		}
		const std::string& name = pending.message->name;
		// Looked up each time: an earlier handler may have ended the Client or the target. A Server's Message to a
		// Remote Client needs no Client entity.
		flecs::entity_t client = 0;
		if (pending.toServer || !pending.remote) {
			client = pending.remote ? pending.client : world.get<MessageState>().localClient;
			if (client == 0 || !world.is_alive(client)) {
				ecs::Log(world).debug("[Networking] Dropped {}: there is no Client", name);
				continue;
			}
		}
		MessageTarget target{pending.targetId};
		if (pending.targetEntity != 0 || pending.targetId != NetworkId::None) {
			const flecs::entity_t entity = ResolveTarget(world, pending);
			if (entity == 0) {
				// One that is hidden from its Client is no different, here or to the Client.
				ecs::Log(world).debug("[Networking] Dropped {}: its target is gone", name);
				if (pending.remote && pending.toServer) {
					const auto* dropped = world.entity(client).try_get<DroppedTargets>();
					const std::uint32_t count = dropped == nullptr ? 0 : dropped->count;
					stage.entity(client).set<DroppedTargets>({.count = count + 1});
					stage.merge();
				}
				continue;
			}
			target.entity = stage.entity(entity);
			if (target.id == NetworkId::None) {
				target.id = IdOf(world, entity);
			}
		}

		const detail::MessageType& type = pending.message->type;
		if (pending.toServer && type.onServer) {
			type.onServer(stage, stage.entity(client), pending.value.get(), target);
		}
		else if (!pending.toServer && type.onClient) {
			type.onClient(stage, pending.value.get(), target);
		}
		else {
			ecs::Log(world).debug("[Networking] Dropped {}: no handler for this direction", name);
		}
		stage.merge();
	}
}

} // namespace

void RegisterMessaging(const flecs::world& world) {
	world.component<MessageState>();
	world.component<DroppedTargets>().member<std::uint32_t>("count");
	world.set<MessageState>({});

	world.system("CreateLocalClient")
		.kind(flecs::OnLoad)
		.run([](flecs::iter& it) {
			CreateLocalClient(it.stage());
			while (it.next()) {}
		})
		.add<ecs::FrameSample>()
		.add<ecs::ServerOnly>();

	// Immediate, so the stage can be merged after each handler.
	world.system("DeliverMessages")
		.kind(flecs::OnLoad)
		.immediate()
		.run([](flecs::iter& it) {
			DeliverMessages(it.world(), it.stage());
			while (it.next()) {}
		})
		.add<ecs::TickStart>(); // before the simulation, so a handler may switch Scene
}

namespace detail {

std::expected<void, std::string> AddMessageType(const flecs::world& world, MessageType type) {
	const auto fail = [&world](std::string error) -> std::expected<void, std::string> {
		ecs::Log(world).error("[Networking] RegisterMessage: {}", error);
		return std::unexpected(std::move(error));
	};
	if (!ecs::IsRegistered<MessageState>(world)) {
		return fail("the networking module isn't imported");
	}
	if (type.type == 0) {
		return fail("the type isn't a registered component");
	}
	const std::string name = world.entity(type.type).path("::", "").c_str();
	const auto& state = world.get<MessageState>();
	if (state.sealed) {
		return fail(std::format("{} was registered after the first Message was sent", name));
	}
	if (Find(state, type.type)) {
		return fail(std::format("{} is already registered", name));
	}
	if (const auto encodable = CheckEncodable(world, type.type); !encodable) {
		return fail(std::format("{} can't be a Message: {}", name, encodable.error()));
	}
	world.get_mut<MessageState>().types.push_back(
		std::make_shared<const RegisteredMessage>(RegisteredMessage{.name = name, .type = std::move(type)})
	);
	return {};
}

void QueueMessage(
	const flecs::world& world,
	const Recipient recipient,
	const flecs::entity_t client,
	const flecs::entity_t type,
	std::shared_ptr<const void> message,
	const MessageTarget& target
) {
	if (!ecs::IsRegistered<MessageState>(world)) {
		ecs::Log(world).error("[Networking] Send: the networking module isn't imported");
		return;
	}
	MessageState& state = Sealed(world);
	const std::shared_ptr<const RegisteredMessage> registered = Find(state, type);
	if (!registered) {
		ecs::Log(world).error("[Networking] Send: the type isn't a registered Message");
		return;
	}

	const bool toServer = recipient == Recipient::Server;
	const bool isServer = world.get<NetworkStatus>().role == NetworkRole::Server;
	const Session& session = *world.get<SessionState>().session;
	NetworkId targetId = target.id;
	// A Server's is looked up as the Message is sent, when an entity made this Frame has its id.
	if (!isServer && targetId == NetworkId::None && target.entity.id() != 0) {
		targetId = IdOf(world.get_world(), target.entity.id());
		if (targetId == NetworkId::None) {
			ecs::Log(world).warn("[Networking] Dropped {}: its target isn't replicated", registered->name);
			return;
		}
	}
	// Encoded once, and only if a Transport is to carry it.
	const auto encode = [&]() -> std::optional<std::vector<std::byte>> {
		auto bytes = EncodeMessage(world.get_world(), session.encoding, type, targetId, message.get());
		if (!bytes) {
			ecs::Log(world).error("[Networking] Send {}: {}", registered->name, bytes.error());
			return std::nullopt;
		}
		return std::move(*bytes);
	};

	if (!isServer) {
		if (!toServer) {
			ecs::Log(world).error("[Networking] Send {}: a Remote Client can't send as the Server", registered->name);
		}
		else if (!session.server || !session.server->joined) {
			ecs::Log(world).error("[Networking] Send {}: a Remote Client has no Session", registered->name);
		}
		else if (const auto bytes = encode()) {
			const auto& server = *session.server;
			QueueMessageFrame(world, server.transport, server.connection, *bytes, registered->name);
		}
		return;
	}
	if (toServer && !world.get<NetworkSettings>().localClient) {
		ecs::Log(world).error("[Networking] Send {}: there is no Local Client to send it", registered->name);
		return;
	}

	// Framed for each Client as it is sent, as one may not have the target.
	const bool addressed = target.id != NetworkId::None || target.entity.id() != 0;
	const TargetedMessage targeted{
		.message = registered,
		.value = message,
		.target = target.entity.id(),
		.id = target.id,
	};

	if (recipient == Recipient::OneClient && (client == 0 || client != state.localClient)) {
		const auto peer =
			std::ranges::find(session.peers, client, [](const auto& entry) { return entry.second.client; });
		if (client == 0 || peer == session.peers.end()) {
			ecs::Log(world).error("[Networking] Send {}: that entity isn't a connected Client", registered->name);
		}
		else if (addressed) {
			QueueTargetedMessage(world, peer->second.transport, peer->first, targeted);
		}
		else if (const auto bytes = encode()) {
			QueueMessageFrame(world, peer->second.transport, peer->first, *bytes, registered->name);
		}
		return;
	}
	if (recipient == Recipient::AllClients) {
		std::optional<std::vector<std::byte>> bytes;
		for (const auto& [connection, peer] : session.peers) {
			if (peer.client == 0) {
				continue;
			}
			if (addressed) {
				QueueTargetedMessage(world, peer.transport, connection, targeted);
				continue;
			}
			if (!bytes && !(bytes = encode())) {
				break;
			}
			QueueMessageFrame(world, peer.transport, connection, *bytes, registered->name);
		}
	}

	state.pending.push_back({
		.message = registered,
		.toServer = toServer,
		.value = std::move(message),
		.targetId = target.id,
		.targetEntity = target.entity.id(),
	});
}

} // namespace detail

std::optional<std::string> QueueReceived(
	const flecs::world& world,
	const MessageEncoding encoding,
	const std::span<const std::byte> bytes,
	const bool toServer,
	const flecs::entity_t client
) {
	auto decoded = DecodeMessage(world, encoding, bytes);
	if (!decoded) {
		return "a Message doesn't decode: " + decoded.error();
	}
	world.get_mut<MessageState>().pending.push_back({
		.message = std::move(decoded->message),
		.toServer = toServer,
		.remote = true,
		.client = client,
		.value = std::move(decoded->value),
		.targetId = decoded->target,
	});
	return std::nullopt;
}

void CreateLocalClient(const flecs::world& world) {
	if (!world.get<NetworkSettings>().localClient) {
		return;
	}
	auto& state = world.get_mut<MessageState>();
	if (state.localClient == 0 || !world.is_alive(state.localClient)) {
		state.localClient = world.entity().add<LocalClient>().add<Client>().id();
	}
}

void DropReceived(const flecs::world& world) {
	std::erase_if(world.get_mut<MessageState>().pending, [](const PendingMessage& pending) { return pending.remote; });
}

void RemoveLocalClient(const flecs::world& world) {
	auto& state = world.get_mut<MessageState>();
	const flecs::entity_t localClient = std::exchange(state.localClient, 0);
	std::erase_if(state.pending, [](const PendingMessage& pending) { return !pending.remote; });
	if (localClient != 0 && world.is_alive(localClient)) {
		world.entity(localClient).destruct();
	}
}

void HashMessageTypes(const flecs::world& world, Fingerprint& fingerprint) {
	const MessageState& state = Sealed(world);
	fingerprint.Add(static_cast<std::uint64_t>(state.types.size()));
	for (const auto& message : state.types) {
		fingerprint.Add(message->name);
		HashType(world, message->type.type, fingerprint);
	}
}

std::expected<std::vector<std::byte>, std::string> EncodeMessage(
	const flecs::world& world,
	const MessageEncoding encoding,
	const flecs::entity_t type,
	const NetworkId target,
	const void* value
) {
	const MessageState& state = Sealed(world);
	const auto found = std::ranges::find(state.types, type, [](const auto& message) { return message->type.type; });
	if (found == state.types.end()) {
		return std::unexpected("not a registered Message type");
	}

	std::vector<std::byte> bytes;
	if (encoding == MessageEncoding::Binary) {
		// Message id, target, body.
		AppendUint32(bytes, static_cast<std::uint32_t>(found - state.types.begin()));
		AppendUint32(bytes, static_cast<std::uint32_t>(target));
		if (const auto body = EncodeBinary(world, type, value, bytes); !body) {
			return std::unexpected(body.error());
		}
		return bytes;
	}

	auto body = EncodeJson(world, type, value);
	if (!body) {
		return std::unexpected(body.error());
	}
	// The name rather than the id: JSON is there to be read.
	return DumpJson({
		{"message", (*found)->name},
		{"target", static_cast<std::uint32_t>(target)},
		{"body", std::move(*body)},
	});
}

std::expected<DecodedMessage, std::string>
DecodeMessage(const flecs::world& world, const MessageEncoding encoding, const std::span<const std::byte> bytes) {
	const MessageState& state = Sealed(world);
	DecodedMessage decoded;

	if (encoding == MessageEncoding::Binary) {
		std::span<const std::byte> rest = bytes;
		const auto id = TakeUint32(rest);
		const auto target = TakeUint32(rest);
		if (!id || !target) {
			return std::unexpected("too short for a Message");
		}
		if (*id >= state.types.size()) {
			return std::unexpected("unknown Message id");
		}
		decoded.message = state.types[*id];
		decoded.target = static_cast<NetworkId>(*target);
		decoded.value = decoded.message->type.create();
		if (const auto body = DecodeBinary(world, decoded.message->type.type, decoded.value.get(), rest); !body) {
			return std::unexpected(decoded.message->name + ": " + body.error());
		}
		return decoded;
	}

	const auto json = ParseJson(bytes);
	if (!json) {
		return std::unexpected(json.error());
	}
	if (!json->is_object() || json->size() != 3) {
		return std::unexpected("not a Message");
	}
	const auto name = json->find("message");
	const auto target = json->find("target");
	const auto body = json->find("body");
	if (name == json->end()
		|| target == json->end()
		|| body == json->end()
		|| !name->is_string()
		|| !target->is_number_unsigned()
		|| target->get<std::uint64_t>() > std::numeric_limits<std::uint32_t>::max()) {
		return std::unexpected("not a Message");
	}
	const auto found = std::ranges::find(state.types, name->get_ref<const std::string&>(), [](const auto& message) {
		return message->name;
	});
	if (found == state.types.end()) {
		return std::unexpected("unknown Message name");
	}
	decoded.message = *found;
	decoded.target = static_cast<NetworkId>(target->get<std::uint32_t>());
	decoded.value = decoded.message->type.create();
	if (const auto result = DecodeJson(world, decoded.message->type.type, decoded.value.get(), *body); !result) {
		return std::unexpected(decoded.message->name + ": " + result.error());
	}
	return decoded;
}

} // namespace engine::networking
