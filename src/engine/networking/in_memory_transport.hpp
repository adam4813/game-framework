#pragma once

#include <memory>

#include "transport.hpp"

namespace engine::networking {

struct InMemorySettings {
	// Realistic for a real Transport, so code that fits here fits there.
	std::size_t largestReliableMessage = 512 * 1024;
	// About what a UDP datagram carries after its headers.
	std::size_t largestUnreliableMessage = 1200;
	// How many bytes may wait for a peer to Poll() them, on each connection, each way. A reliable Message past this ends
	// the connection; an unreliable one is dropped.
	std::size_t sendQueueBytes = std::size_t{64} * 1024 * 1024;
};

// A Transport within one process: one listening end that any number of connecting ends join. No threads, sockets or
// clock: what one end sends, the other sees on its next Poll(), and nothing is lost or reordered. Wrap an end in a
// NetworkConditioner for a worse network. It knows no remote addresses.
//
// A destroyed end closes its connections, and the ends may be destroyed in any order.
class InMemoryTransport final : public ITransport {
public:
	// A listening end.
	explicit InMemoryTransport(InMemorySettings settings = {});
	~InMemoryTransport() override;
	InMemoryTransport(const InMemoryTransport&) = delete;
	InMemoryTransport& operator=(const InMemoryTransport&) = delete;

	// A new end whose Connect() reaches this listening end, whatever the address. It has this end's settings. Call it
	// on a listening end only.
	[[nodiscard]] std::unique_ptr<InMemoryTransport> MakeConnectingEnd() const;

	// Only a connecting end connects. With the listening end gone, Disconnected follows.
	std::expected<ConnectionId, std::string> Connect(std::string_view address) override;
	void Send(ConnectionId connection, Lane lane, std::span<const std::byte> payload) override;
	void Disconnect(ConnectionId connection, std::string_view reason) override;
	[[nodiscard]] std::size_t LargestMessage(ConnectionId connection, Lane lane) const override;
	// What the peer hasn't polled yet.
	[[nodiscard]] std::size_t Unacknowledged(ConnectionId connection) const override;
	[[nodiscard]] std::optional<std::string> RemoteAddress(ConnectionId connection) const override;
	std::optional<std::chrono::microseconds> SilentFor(ConnectionId connection) const override;
	std::vector<TransportEvent> Poll() override;

	// For tests, a dead peer: from now on nothing passes between this end and the others, either way, and neither side
	// is told, not even of a close.
	void Vanish();

	// For tests, a peer whose game loop is blocked while its machine still answers: from now on SilentFor() says this
	// end's peers were just heard.
	void HearPeerMachines();

private:
	struct Node;

	InMemoryTransport(InMemorySettings settings, std::weak_ptr<Node> listener);
	[[nodiscard]] std::size_t Limit(Lane lane) const;

	InMemorySettings settings;
	std::shared_ptr<Node> node;
	// The listening end a connecting end joins. Never set on a listening end.
	std::weak_ptr<Node> listener;
	bool listening;
};

} // namespace engine::networking
