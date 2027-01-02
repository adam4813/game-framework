#pragma once

// GameNetworkingSockets behind the Transport seam: a desktop Server opened on a UDP port, joined by host and port.
// The library engine_networking_gns, which links beside engine_lib (option ENABLE_NETWORKING_GNS). The library's own
// headers stay in this folder's sources.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string_view>

#include <flecs.h>

#include "engine/networking/transport.hpp"

namespace engine::networking {

// The port a Join takes when its address names none.
inline constexpr std::uint16_t kGnsDefaultPort = 27800;

// What may wait, received and not yet polled, on each connection of a listening end. Past it a reliable Message isn't
// acknowledged, so its sender holds it and sends it again, and an unreliable one is dropped. It is four of the largest
// Message, and twice what a Server lets wait from one Client (1 MB), so that limit is reached before this one. The
// library counts it for each of its lanes, of which our vcpkg port lets a peer use 3 (vcpkg-ports/gamenetworkingsockets).
inline constexpr std::size_t kGnsServerReceiveQueueBytes = std::size_t{2} * 1024 * 1024;

struct GnsSettings {
	// How many bytes may wait to be sent on each connection. A reliable Message past this ends the connection. It is
	// far above what networking's pacing lets wait.
	std::size_t sendQueueBytes = std::size_t{64} * 1024 * 1024;
	// A connection ends when nothing has arrived from the peer's machine for this long.
	std::chrono::milliseconds silence = std::chrono::seconds{10};
};

// An end of GameNetworkingSockets over UDP, either listening or connecting. Connections are encrypted but not
// authenticated.
//
// A Connect() address is `host:port`, `[IPv6]:port`, or a host alone, which takes kGnsDefaultPort. A name is looked up
// on a thread of its own, and one that can't be found ends the connection with Disconnected, as NoRoute.
//
// Disconnect() and the destructor keep a connection open until the peer has every reliable Message. The destructor
// waits for that, half a second at most.
class GnsTransport final : public ITransport {
public:
	// An end that Connect()s. It trusts its Server with a large receive queue.
	[[nodiscard]] static std::expected<std::unique_ptr<GnsTransport>, std::string>
	MakeConnectingEnd(const GnsSettings& settings = {});
	// An end that listens on `port`, which must not be 0. `bindAddress` is the numeric IP address of the interface to
	// listen on, such as 127.0.0.1; empty is every interface. The error says why it can't listen.
	[[nodiscard]] static std::expected<std::unique_ptr<GnsTransport>, std::string>
	MakeListeningEnd(std::uint16_t port, std::string_view bindAddress = {}, const GnsSettings& settings = {});

	~GnsTransport() override;
	GnsTransport(const GnsTransport&) = delete;
	GnsTransport& operator=(const GnsTransport&) = delete;

	std::expected<ConnectionId, std::string> Connect(std::string_view address) override;
	void Send(ConnectionId connection, Lane lane, std::span<const std::byte> payload) override;
	void Disconnect(ConnectionId connection, std::string_view reason) override;
	[[nodiscard]] std::size_t LargestMessage(ConnectionId connection, Lane lane) const override;
	[[nodiscard]] std::size_t Unacknowledged(ConnectionId connection) const override;
	[[nodiscard]] std::optional<std::string> RemoteAddress(ConnectionId connection) const override;
	[[nodiscard]] std::optional<std::chrono::microseconds> SilentFor(ConnectionId connection) const override;
	std::vector<TransportEvent> Poll() override;

private:
	struct Impl;

	explicit GnsTransport(std::unique_ptr<Impl> impl);

	std::unique_ptr<Impl> impl;
};

// Registers GameNetworkingSockets with `world`: a Join to a plain address and a Host with HostOptions::port use it.
// Call once per world at startup, with the `networking` module imported.
void RegisterGnsTransport(const flecs::world& world);

} // namespace engine::networking
