#pragma once

// WebRTC data channels behind the Transport seam, given the signaling that brings the two ends together. The library
// engine_networking_webrtc, which links beside engine_lib (option ENABLE_NETWORKING_WEBRTC). The headers of what it is
// built on stay in this folder's sources.

#include <chrono>
#include <cstddef>
#include <expected>
#include <memory>
#include <string>
#include <string_view>

#include "engine/networking/transport.hpp"
#include "signaling.hpp"

namespace engine::networking {

// The largest Message on each Lane, between two ends of this adapter. A peer that takes less lowers them.
inline constexpr std::size_t kWebRtcLargestReliable = std::size_t{256} * 1024;
// What goes in one packet, so an unreliable Message is never split and lost by halves.
inline constexpr std::size_t kWebRtcLargestUnreliable = 1150;
// What may wait, received and not yet polled, on each reliable connection of a listening end. Past it the connection
// ends: the library has no way to hold a sender back. Twice what a Server lets wait from one Client (1 MB), so that
// limit is reached before this one.
inline constexpr std::size_t kWebRtcServerReceiveQueueBytes = std::size_t{2} * 1024 * 1024;
// How long a connection may take to open. It ends before the module's join limit, with room to spare, so that a Join
// that found no route says so rather than running out of time.
inline constexpr std::chrono::milliseconds kWebRtcSetupTimeout = kJoinTimeout - std::chrono::seconds{5};

struct WebRtcSettings {
	// How many bytes may wait to be sent on each connection. A reliable Message past this ends the connection. It is
	// far above what networking's pacing lets wait.
	std::size_t sendQueueBytes = std::size_t{64} * 1024 * 1024;
	// A connection ends when nothing has arrived from the peer's machine for this long.
	std::chrono::milliseconds silence = std::chrono::seconds{10};
	// A connection not open this long after it was started is given up: as NoRoute if the offer and answer had crossed.
	// Past kJoinTimeout the module gives up first, and a player is only told the Server didn't respond.
	std::chrono::milliseconds setupTimeout = kWebRtcSetupTimeout;
	// The numeric IP address of the one interface to use, such as 127.0.0.1. Empty is every interface.
	std::string bindAddress{};
};

// An end of WebRTC, either listening or connecting. Connections are encrypted, and only as trustworthy as the signaling
// that brought them together.
//
// A connecting end connects once, to whatever its signaling leads to, so Connect() ignores the address. A peer that
// says it takes less than kWebRtcLargestUnreliable is refused.
//
// Disconnect() and the destructor keep a connection open until the peer has every reliable Message, the destructor for
// half a second at most: on desktop it waits that long; in a browser it returns at once and the page finishes.
class WebRtcTransport final : public ITransport {
public:
	[[nodiscard]] static std::unique_ptr<WebRtcTransport>
	MakeConnectingEnd(std::shared_ptr<ISignaling> signaling, const WebRtcSettings& settings = {});
	[[nodiscard]] static std::unique_ptr<WebRtcTransport>
	MakeListeningEnd(std::shared_ptr<ISignaling> signaling, const WebRtcSettings& settings = {});

	~WebRtcTransport() override;
	WebRtcTransport(const WebRtcTransport&) = delete;
	WebRtcTransport& operator=(const WebRtcTransport&) = delete;

	std::expected<ConnectionId, std::string> Connect(std::string_view address) override;
	void Send(ConnectionId connection, Lane lane, std::span<const std::byte> payload) override;
	void Disconnect(ConnectionId connection, std::string_view reason) override;
	[[nodiscard]] std::size_t LargestMessage(ConnectionId connection, Lane lane) const override;
	// The library doesn't say what the peer has acknowledged, so this counts what no answer to a ping has covered.
	[[nodiscard]] std::size_t Unacknowledged(ConnectionId connection) const override;
	[[nodiscard]] std::optional<std::string> RemoteAddress(ConnectionId connection) const override;
	[[nodiscard]] std::optional<std::chrono::microseconds> SilentFor(ConnectionId connection) const override;
	std::vector<TransportEvent> Poll() override;

private:
	struct Impl;

	explicit WebRtcTransport(std::unique_ptr<Impl> impl);

	std::unique_ptr<Impl> impl;
};

} // namespace engine::networking
