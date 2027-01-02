#pragma once

// Where one peer connection's callbacks land, until the WebRTC Transport's Poll() takes it. The library calls from its
// own threads, so everything here is locked, bounded, and answers what can't wait for a Poll().

#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "peer.hpp"

namespace engine::networking::webrtc {

// The Transport's own words, sent as text so no game's Message can be taken for one. A ping and its pong are followed by
// the ping's number.
inline constexpr char kPing = 'p';
inline constexpr char kPong = 'o';
// Followed by the reason.
inline constexpr char kGoodbye = 'b';
inline constexpr char kGoodbyeAcknowledged = 'a';
inline constexpr std::size_t kLargestReason = 1024;

struct InboxLimits {
	std::size_t largestReliable;
	std::size_t largestUnreliable;
	// What may wait to be polled. Past the reliable bounds the connection ends; past the unreliable ones the oldest go.
	std::size_t reliableBytes;
	std::size_t reliableMessages;
	std::size_t unreliableBytes;
	std::size_t unreliableMessages;
};

struct Goodbye {
	std::string reason;
};

struct Ended {
	std::string reason;
	DisconnectKind kind{DisconnectKind::Other};
	// The signaling service's error code, when it is why.
	std::string code{};
};

class Inbox final : public IPeerSink {
public:
	using Payload = std::vector<std::byte>;
	// What the reliable channel brought, and the end of the connection, in order.
	using Arrival = std::variant<Payload, Goodbye, Ended>;
	using Signal = std::variant<SignalDescription, SignalCandidate>;

	struct Taken {
		// To send on through signaling.
		std::vector<Signal> signals;
		std::deque<Payload> unreliable;
		std::deque<Arrival> reliable;
	};

	explicit Inbox(const InboxLimits& limits);

	void OnDescription(SignalDescription description) override;
	void OnCandidate(SignalCandidate candidate) override;
	void OnOpen(Lane lane) override;
	void OnMessage(Lane lane, std::span<const std::byte> payload) override;
	std::optional<std::string> OnText(std::string_view text) override;
	void OnViolation(std::string_view what) override;
	void OnClosed(std::string_view reason, DisconnectKind kind) override;

	// The signals waiting, and with `messages` everything else too.
	[[nodiscard]] Taken Take(bool messages);
	// The numbers the peer has echoed in its pongs since the last call.
	[[nodiscard]] std::vector<std::string> TakeEchoes();

	// Both Lanes' channels have opened.
	[[nodiscard]] bool Open() const;
	// Why the Transport must end the connection: the peer broke a rule or a bound.
	[[nodiscard]] std::optional<std::string> Broken() const;
	[[nodiscard]] std::optional<Ended> Closed() const;
	// The peer has this end's goodbye.
	[[nodiscard]] bool Acknowledged() const;
	// When anything last arrived from the peer.
	[[nodiscard]] std::chrono::steady_clock::time_point Heard() const;

private:
	void Stamp();
	void Break(std::string_view why);

	const InboxLimits limits;
	std::atomic<std::chrono::steady_clock::rep> heard{0};

	mutable std::mutex mutex;
	Taken waiting;
	std::vector<std::string> echoes;
	std::size_t reliableBytes{0};
	std::size_t unreliableBytes{0};
	bool open[2]{false, false};
	bool saidGoodbye{false};
	bool acknowledged{false};
	std::optional<std::string> broken;
	std::optional<Ended> closed;
	std::chrono::steady_clock::time_point lastPong{};
};

} // namespace engine::networking::webrtc
