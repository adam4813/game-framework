#pragma once

#include <array>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <utility>
#include <variant>

#include "engine/ecs/ecs.hpp"
#include "transport.hpp"

namespace engine::networking {

// How bad a network the Network Conditioner makes. Each value applies each way, so a round trip takes twice the lag.
struct ConditionerSettings {
	std::chrono::milliseconds lag{0};
	// Each Message's delay is the lag plus or minus up to this, evenly spread, never below zero.
	std::chrono::milliseconds jitter{0};
	// The share of Messages lost, 0 to 100. A lost unreliable Message is gone. A lost reliable one is sent again, which
	// shows as a delay.
	float lossPercent = 0.0F;
};

// The time the Network Conditioner holds Messages against. The caller supplies it, so a test steps it.
using ConditionerClock = std::function<std::chrono::microseconds()>;

// A Transport that makes another Transport a worse network. It holds each Message, both the ones this end sends and the
// ones it receives, until a delivery time drawn from the lag, jitter and loss. On the unreliable Lane it also loses
// Messages, and jitter reorders them; on the reliable Lane it only delays, keeping order and losing nothing. Connect,
// accept and disconnect events wait behind the reliable Messages before them.
//
// Held Messages move only when Poll() runs. Given the same seed, settings, clock readings and calls, it holds, drops and
// delivers exactly the same way on every platform.
class NetworkConditioner final : public ITransport {
public:
	NetworkConditioner(
		std::unique_ptr<ITransport> inner,
		ConditionerSettings settings,
		ConditionerClock clock,
		std::uint64_t seed
	);
	// Hands the inner Transport every send and close still held, in order, without their delay.
	~NetworkConditioner() override;

	std::expected<ConnectionId, std::string> Connect(std::string_view address) override;
	void Send(ConnectionId connection, Lane lane, std::span<const std::byte> payload) override;
	// Closes once the reliable Messages held for the connection have gone out, so the peer gets them first.
	void Disconnect(ConnectionId connection, std::string_view reason) override;
	[[nodiscard]] std::size_t LargestMessage(ConnectionId connection, Lane lane) const override;
	[[nodiscard]] std::optional<std::string> RemoteAddress(ConnectionId connection) const override;
	// What the inner Transport hears: its machine's answer isn't delayed or lost.
	[[nodiscard]] std::optional<std::chrono::microseconds> SilentFor(ConnectionId connection) const override;
	std::vector<TransportEvent> Poll() override;

private:
	// What the inner Transport said about a connection. Kept here, since it may forget a connection while this one still
	// holds its events.
	struct Peer {
		std::array<std::size_t, 2> largest{};
		std::optional<std::string> address;
	};

	// An event on its way to the caller.
	struct Arriving {
		TransportEvent event;
		Peer peer;
	};

	// A send or close on its way to the inner Transport.
	using Leaving = std::variant<Received, Disconnected>;
	// Ordered by delivery time, then by when it was held, so equal times keep their order.
	using HoldKey = std::pair<std::chrono::microseconds, std::uint64_t>;

	[[nodiscard]] std::chrono::microseconds DeliveryTime(std::chrono::microseconds now, Lane lane);
	[[nodiscard]] bool Loses();
	void Hold(TransportEvent event, std::chrono::microseconds now);
	void Release(std::chrono::microseconds now);

	std::unique_ptr<ITransport> inner;
	ConditionerSettings settings;
	ConditionerClock clock;
	// Its own generator rather than the world's ecs::RngState singleton: the network isn't simulation, and drawing from
	// the world's would make a Server's simulation depend on its Clients' network.
	engine::ecs::RngState rng;
	std::uint64_t held = 0;
	std::map<HoldKey, Leaving> leaving;
	std::map<HoldKey, Arriving> arriving;
	// The latest delivery time on each connection's reliable Lane, each way, which later reliable Messages and
	// connection events can't go before.
	std::map<ConnectionId, std::chrono::microseconds> reliableOut;
	std::map<ConnectionId, std::chrono::microseconds> reliableIn;
	// The connections the caller has been told of.
	std::map<ConnectionId, Peer> peers;
	std::vector<ConnectionId> ended;
	// Connections this end has closed, whose close may still be held. Nothing more is sent or delivered on them.
	std::set<ConnectionId> closed;
};

} // namespace engine::networking
