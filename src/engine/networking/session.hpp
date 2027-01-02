#pragma once

// Sessions: one world hosts, others join it as Remote Clients.

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include <flecs.h>

#include "engine/ecs/registration.hpp"
#include "networking_components.hpp"
#include "transport.hpp"

namespace engine::networking {

// Singleton: the clock networking measures seconds against, such as how long a join may take. It starts as the
// machine's steady clock; a test replaces it. Frame dt is clamped, so it can't serve.
struct NetworkClock {
	std::function<std::chrono::microseconds()> now;
};

// How a Server opens to others.
struct HostOptions {
	// Listening ends the caller made itself, beside those the registered adapters make.
	std::vector<std::shared_ptr<ITransport>> transports;
	// The most Client entities at once, the Local Client included. A joiner beyond it is refused.
	int maxClients{8};
	// How Messages travel during the Session. Json is for reading them.
	MessageEncoding encoding{MessageEncoding::Binary};
	// The UDP port to be joined on by host and port. Empty asks for none.
	std::optional<std::uint16_t> port{};
	// The numeric IP address of the interface an adapter listens on, such as 127.0.0.1. Empty is every interface.
	std::string bindAddress{};
	// For tests only: holds the bytes on their way to each Remote Client at this many, in place of the window pacing
	// would choose. 0 leaves pacing on.
	std::size_t fixedPacingWindow{0};
};

// What one kind of Transport gives networking: which addresses it takes and how to make its ends. The first
// registered adapter that takes an address is used. A function may be left empty.
struct TransportAdapter {
	std::function<bool(std::string_view address)> takes;
	// A new end for a Join to `address`. The module calls Connect(address) on it.
	// `settings` holds the silence setting, which the end must notice a lost peer within.
	std::function<std::expected< std::shared_ptr<ITransport>, std::string>(
		std::string_view address,
		const NetworkSettings& settings
	)>
		connect;
	// A listening end for a Host, or null when these options ask nothing of this adapter.
	std::function<std::expected< std::shared_ptr<ITransport>, std::string>(
		const HostOptions& options,
		const NetworkSettings& settings
	)>
		listen;
};

// Call once per world at startup, with the `networking` module imported.
void RegisterTransportAdapter(const flecs::world& world, TransportAdapter adapter);

// What to join: an address, which picks the adapter, or a connecting end the caller made.
struct JoinTarget {
	JoinTarget(std::string address) : address(std::move(address)) {}
	JoinTarget(const char* address) : address(address) {}
	JoinTarget(std::shared_ptr<ITransport> transport, std::string address = {}) :
			address(std::move(address)), transport(std::move(transport)) {}

	std::string address;
	std::shared_ptr<ITransport> transport;
};

// Opens the Server to others, in place, at the start of the next Frame. A running offline game goes on and its
// player stays the Local Client. Refused with an error while hosting, joining or joined. A failure to open shows in
// NetworkStatus.
void Host(const flecs::world& world, HostOptions options = {});

// The game's check of a joiner, from their join data and, where the Transport knows it, their address. An error is the
// reason the joiner is shown. It runs before the Client limit is checked, so it may destroy another Client entity
// (someone's old one) to free a seat. `world` queues changes until it returns.
template<typename T>
using AcceptFunction = std::function<std::expected<
	void,
	std::string>(const flecs::world& world, const T& joinData, const std::optional<std::string>& address)>;

namespace detail {

// The game's join data type with its value erased.
struct JoinDataType {
	flecs::entity_t type{0};
	std::shared_ptr<void> (*create)(){nullptr};
	void (*set)(flecs::entity client, const void* data){nullptr};
	std::function<std::expected<void, std::string>(const flecs::world&, const void*, const std::optional<std::string>&)>
		accept;
};

void AddJoinDataType(const flecs::world& world, JoinDataType type);

// `type` is 0 for a Join without data; `data` is then null.
void QueueJoin(const flecs::world& world, JoinTarget target, flecs::entity_t type, std::shared_ptr<const void> data);

} // namespace detail

// Names the struct every join request of this game carries, and optionally checks joiners by it. Call once, in every
// role, before a Join or Host, with T registered and reflected as for a Message. The Server puts the joiner's T on
// their Client entity before adding the Client tag. An error is logged.
template<typename T>
	requires std::default_initializable<T> && std::copy_constructible<T>
void RegisterJoinData(const flecs::world& world, AcceptFunction<T> accept = {}) {
	detail::JoinDataType type;
	type.type = ecs::IsRegistered<T>(world) ? static_cast<flecs::entity_t>(world.id<T>()) : 0;
	type.create = [] { return std::shared_ptr<void>(std::make_shared<T>()); };
	type.set = [](const flecs::entity client, [[maybe_unused]] const void* data) {
		if constexpr (std::is_empty_v<T>) {
			client.add<T>();
		}
		else {
			client.set<T>(*static_cast<const T*>(data));
		}
	};
	if (accept) {
		type.accept = [accept = std::move(
						   accept
					   )](const flecs::world& w, const void* data, const std::optional<std::string>& address) {
			return accept(w, *static_cast<const T*>(data), address);
		};
	}
	detail::AddJoinDataType(world, std::move(type));
}

// Joins a Server, starting at the next Frame. Until the Server's Welcome the world stays as it is, still playing; a
// failed join changes only NetworkStatus. At the Welcome the Local Client is removed, then the world becomes a Remote
// Client, then the status says Joined. Gives up after 20 seconds. Refused with an error while hosting, joining or
// joined. Without `joinData` a registered join data type is sent with its default values.
inline void Join(const flecs::world& world, JoinTarget target) {
	detail::QueueJoin(world, std::move(target), 0, nullptr);
}

template<typename T>
void Join(const flecs::world& world, JoinTarget target, const T& joinData) {
	const flecs::entity_t type =
		ecs::IsRegistered<T>(world) ? static_cast<flecs::entity_t>(world.id<T>()) : flecs::entity_t{0};
	detail::QueueJoin(world, std::move(target), type, std::make_shared<const T>(joinData));
}

// Ends this world's part in networking, at the start of the next Frame, and does nothing where there is none.
// A Remote Client, joined or frozen, says goodbye, drops the Session and becomes a private Server with a new Local
// Client; its Level is the game's to unload. A hosting Server closes to others: each Remote Client is told, its Client
// entity goes, and the hosting player plays on. A join in progress is cancelled. Leave, then Host or Join, in one Frame
// works.
void Leave(const flecs::world& world);

// Ends a Remote Client's Session: it is told `reason`, its Client entity goes and it no longer counts toward the limit.
// It takes effect at the next point networking runs: within this Frame, or, from the accept function, before the limit
// is checked.
void Kick(const flecs::entity& client, std::string reason);

// The Server says which Level it is in: call it once this world has the Level up and the one before gone, and again for
// every change of Level, a reload of the same one included, hosting or not. Every Remote Client is told, loads it and
// reports ready; until then it is sent no entities. Replicated entities of the Level get new Network Ids, and what the
// Level before lost is forgotten. An error in a Remote Client's world.
void AnnounceLevel(const flecs::world& world, std::string level);

// A Remote Client says it has loaded the Level: `levelNumber` is the NetworkStatus::levelNumber it read as it began
// loading. Ignored, with a debug line, once the Server has announced another. Does nothing in any other world.
void ReportLevelReady(const flecs::world& world, std::uint32_t levelNumber);

} // namespace engine::networking
