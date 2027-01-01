#pragma once

// What the WebRTC Transport needs from a platform: one peer connection with a data channel for each Lane. rtc_peer.cpp
// is the desktop one. The Transport above names no library.

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/networking/transport.hpp"
#include "signaling.hpp"

namespace engine::networking::webrtc {

// Where a peer connection reports. It may be called from any thread, and from several at once.
class IPeerSink {
public:
	virtual ~IPeerSink() = default;

	virtual void OnDescription(SignalDescription description) = 0;
	virtual void OnCandidate(SignalCandidate candidate) = 0;
	// A Lane's channel can be sent on.
	virtual void OnOpen(Lane lane) = 0;
	// A game's Message.
	virtual void OnMessage(Lane lane, std::span<const std::byte> payload) = 0;
	// The Transport's own word to its peer, on the reliable channel. Returns what to send back at once, on this thread.
	virtual std::optional<std::string> OnText(std::string_view text) = 0;
	// The peer broke the rules, such as by opening a channel of its own.
	virtual void OnViolation(std::string_view what) = 0;
	// The connection ended or couldn't be made. `noRoute` when no way to the peer was found.
	virtual void OnClosed(std::string_view reason, bool noRoute) = 0;
};

struct PeerConfig {
	std::vector<IceServer> iceServers;
	// The numeric address of the one interface to use. Empty is every interface.
	std::string bindAddress;
	// The library's own limit on a Message it receives. It cuts a longer one to this, so it is above the Transport's.
	std::size_t receiveLimit{0};
	// Whether this end makes the offer.
	bool offers{false};
};

class IPeer {
public:
	// After it returns, the sink isn't called again.
	virtual ~IPeer() = default;

	// The other side's offer or answer. False when it can't be used. An answering end answers through the sink.
	virtual bool SetRemoteDescription(const SignalDescription& description) = 0;
	virtual void AddRemoteCandidate(const SignalCandidate& candidate) = 0;

	// Both are false when the channel won't take it.
	virtual bool Send(Lane lane, std::span<const std::byte> payload) = 0;
	virtual bool SendText(std::string_view text) = 0;

	// Bytes queued here that the library hasn't passed on.
	[[nodiscard]] virtual std::size_t Buffered() const = 0;
	// The largest Message the other end says it takes.
	[[nodiscard]] virtual std::size_t RemoteReceiveLimit() const = 0;
	// The other end of the route in use, as `ip:port` or `[ip]:port`.
	[[nodiscard]] virtual std::optional<std::string> RemoteAddress() const = 0;

	// Closes in an orderly way, which takes a while; Closed() says when it is done.
	virtual void Close() = 0;
	[[nodiscard]] virtual bool Closed() const = 0;
};

// The platform's peer connection, reporting to `sink`, which it keeps alive as long as it may call it. An offering one
// starts at once. Null when one can't be made.
[[nodiscard]] std::unique_ptr<IPeer> MakePeer(const PeerConfig& config, std::shared_ptr<IPeerSink> sink);

} // namespace engine::networking::webrtc
