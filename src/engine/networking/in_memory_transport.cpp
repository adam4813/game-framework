#include "in_memory_transport.hpp"

#include <cassert>
#include <map>
#include <utility>

namespace engine::networking {

// What a peer can reach of an end: the events waiting for its next Poll(), and its side of each connection.
struct InMemoryTransport::Node {
	struct Connection {
		// Empty once the peer closed, or if there never was one.
		std::weak_ptr<Node> peer;
		ConnectionId peerId{};
		// Its Connected or Accepted has been returned by Poll().
		bool announced = false;
		// Bytes in `inbox`, sent on this connection.
		std::size_t waiting = 0;
		std::size_t waitingReliable = 0; // of those, the reliable ones
	};

	// Ordered, so an end closes its connections in the order it made them.
	std::map<ConnectionId, Connection> connections;
	std::vector<TransportEvent> inbox;
	// Reported Disconnected by the last Poll(), and forgotten by the next.
	std::vector<ConnectionId> ended;
	bool vanished = false;
	bool hearsPeers = false;

	// Ends this end's side of `connection`, telling its owner why.
	void Lose(const ConnectionId connection, const std::string_view reason) {
		connections.at(connection).peer.reset();
		inbox.emplace_back(Disconnected{connection, std::string(reason)});
	}
};

InMemoryTransport::InMemoryTransport(const InMemorySettings settings) :
		settings(settings), node(std::make_shared<Node>()), listening(true) {}

InMemoryTransport::InMemoryTransport(const InMemorySettings settings, std::weak_ptr<Node> listener) :
		settings(settings), node(std::make_shared<Node>()), listener(std::move(listener)), listening(false) {}

InMemoryTransport::~InMemoryTransport() {
	while (!node->connections.empty()) {
		Disconnect(node->connections.begin()->first, "transport closed");
	}
}

std::unique_ptr<InMemoryTransport> InMemoryTransport::MakeConnectingEnd() const {
	assert(listening);
	return std::unique_ptr<InMemoryTransport>(new InMemoryTransport(settings, node));
}

std::expected<ConnectionId, std::string> InMemoryTransport::Connect(std::string_view /*address*/) {
	if (listening) {
		return std::unexpected("a listening end only accepts");
	}
	const ConnectionId mine = NextConnectionId();
	Node::Connection& connection = node->connections[mine];
	const auto peer = listener.lock();
	if (peer == nullptr) {
		node->Lose(mine, "nobody is listening");
		return mine;
	}
	const ConnectionId theirs = NextConnectionId();
	connection = {.peer = peer, .peerId = theirs};
	peer->connections[theirs] = {.peer = node, .peerId = mine};
	node->inbox.emplace_back(Connected{mine});
	peer->inbox.emplace_back(Accepted{theirs});
	return mine;
}

void InMemoryTransport::Send(const ConnectionId connection, const Lane lane, const std::span<const std::byte> payload) {
	const auto found = node->connections.find(connection);
	if (found == node->connections.end() || !found->second.announced) {
		return;
	}
	assert(payload.size() <= Limit(lane));
	const auto peer = found->second.peer.lock();
	if (peer == nullptr || node->vanished || peer->vanished) {
		return;
	}
	const ConnectionId theirs = found->second.peerId;
	Node::Connection& other = peer->connections.at(theirs);
	if (other.waiting + payload.size() > settings.sendQueueBytes) {
		if (lane == Lane::Reliable) {
			constexpr std::string_view kReason = "too much was waiting to be sent";
			peer->Lose(theirs, kReason);
			node->Lose(connection, kReason);
		}
		return;
	}
	other.waiting += payload.size();
	if (lane == Lane::Reliable) {
		other.waitingReliable += payload.size();
	}
	peer->inbox.emplace_back(Received{theirs, lane, std::vector<std::byte>(payload.begin(), payload.end())});
}

void InMemoryTransport::Disconnect(const ConnectionId connection, const std::string_view reason) {
	const auto found = node->connections.find(connection);
	if (found == node->connections.end()) {
		return;
	}
	// What was sent is already in the peer's inbox, so the disconnect lands behind it.
	if (const auto peer = found->second.peer.lock(); peer && !node->vanished && !peer->vanished) {
		peer->Lose(found->second.peerId, reason);
	}
	node->connections.erase(found);
	std::erase_if(node->inbox, [&](const TransportEvent& event) {
		return std::visit([&](const auto& e) { return e.connection == connection; }, event);
	});
}

std::size_t InMemoryTransport::LargestMessage(const ConnectionId connection, const Lane lane) const {
	const auto found = node->connections.find(connection);
	return found != node->connections.end() && found->second.announced ? Limit(lane) : 0;
}

std::size_t InMemoryTransport::Unacknowledged(const ConnectionId connection) const {
	const auto found = node->connections.find(connection);
	if (found == node->connections.end() || !found->second.announced) {
		return 0;
	}
	const auto peer = found->second.peer.lock();
	return peer == nullptr ? 0 : peer->connections.at(found->second.peerId).waitingReliable;
}

std::optional<std::string> InMemoryTransport::RemoteAddress(ConnectionId /*connection*/) const { return std::nullopt; }

std::optional<std::chrono::microseconds> InMemoryTransport::SilentFor(const ConnectionId connection) const {
	const auto found = node->connections.find(connection);
	if (!node->hearsPeers || found == node->connections.end() || !found->second.announced) {
		return std::nullopt;
	}
	return std::chrono::microseconds{0};
}

void InMemoryTransport::Vanish() { node->vanished = true; }

void InMemoryTransport::HearPeerMachines() { node->hearsPeers = true; }

std::vector<TransportEvent> InMemoryTransport::Poll() {
	for (const ConnectionId connection : node->ended) {
		node->connections.erase(connection);
	}
	node->ended.clear();

	auto events = std::exchange(node->inbox, {});
	for (auto& [id, connection] : node->connections) {
		connection.waiting = 0;
		connection.waitingReliable = 0;
	}
	for (const auto& event : events) {
		if (const auto* connected = std::get_if<Connected>(&event)) {
			node->connections.at(connected->connection).announced = true;
		}
		else if (const auto* accepted = std::get_if<Accepted>(&event)) {
			node->connections.at(accepted->connection).announced = true;
		}
		else if (const auto* gone = std::get_if<Disconnected>(&event)) {
			node->ended.push_back(gone->connection);
		}
	}
	return events;
}

std::size_t InMemoryTransport::Limit(const Lane lane) const {
	return lane == Lane::Reliable ? settings.largestReliableMessage : settings.largestUnreliableMessage;
}

} // namespace engine::networking
