#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// The Transport seam: what networking needs from whatever carries its Messages. Nothing here knows which library or
// protocol is behind it.
namespace engine::networking {

// A connection, as one end of it sees it. Ids are unique across every Transport in the process, so a Server polling a
// list of Transports can tell their connections apart. 0 is never issued, and no id is reused.
enum class ConnectionId : std::uint32_t {};

// How long the networking module gives a Join before it gives up. A Transport that can say why a connection didn't come
// says so before this.
inline constexpr std::chrono::seconds kJoinTimeout{20};

// The two ways a Message can travel. A Transport may carry them however it likes, as long as it keeps these promises.
enum class Lane : std::uint8_t {
	// Every Message arrives, once, in the order it was sent on this Lane.
	Reliable,
	// A Message arrives once or not at all, and possibly out of order.
	Unreliable,
};

// This end's Connect() reached its peer.
struct Connected {
	ConnectionId connection;
};

// A peer reached this end.
struct Accepted {
	ConnectionId connection;
};

// Why a connection couldn't be made, as far as a player is told apart. A connection that had opened ends as Other.
enum class DisconnectKind : std::uint8_t {
	// None of the others: the peer closed it, it was lost, or the peer didn't answer.
	Other,
	// There is no way to the peer: the address leads nowhere, such as a name that can't be found, or both ends were told
	// of each other and no route between them was found.
	NoRoute,
	// The signaling service has no Server under that Join Code.
	CodeNotFound,
	// The signaling service couldn't be reached, or wouldn't serve this end.
	ServiceUnreachable,
	// The signaling service speaks another version than this build.
	OutdatedGame,
};

// The peer closed the connection, it was lost, or it couldn't be made. Nothing more arrives on it. A connection this
// end closes with Disconnect() ends at once, without this event.
struct Disconnected {
	ConnectionId connection;
	std::string reason;
	DisconnectKind kind{DisconnectKind::Other};
	// The signaling service's own error code, such as "rate_limited", when it was the one that failed the connection.
	std::string code{};
};

// One whole Message, exactly as it was sent.
struct Received {
	ConnectionId connection;
	Lane lane;
	std::vector<std::byte> payload;
};

using TransportEvent = std::variant<Connected, Accepted, Disconnected, Received>;

// One end of a Transport: the connections it opened or accepted, and the Messages on them. Single-threaded: every call
// comes from the thread that calls Poll().
//
// A connection is open at an end from the Poll() that returns its Connected or Accepted, until that end calls
// Disconnect() or a Poll() returns its Disconnected.
class ITransport {
public:
	virtual ~ITransport() = default;

	// Starts a connection to `address`, which the Transport interprets, and returns at once. Connected, or
	// Disconnected if the peer can't be reached, follows from a later Poll(). The id works with Disconnect() straight
	// away. The error says why the address can't be tried at all.
	virtual std::expected<ConnectionId, std::string> Connect(std::string_view address) = 0;

	// Queues a whole Message to the peer. It is dropped unless the connection is open. It must be no larger than
	// LargestMessage() for its Lane. Any number may be sent at once, up to the Transport's send queue: one that can't
	// queue a reliable Message ends the connection, with Disconnected at both ends, rather than leave it out.
	virtual void Send(ConnectionId connection, Lane lane, std::span<const std::byte> payload) = 0;

	// Closes a connection, telling the peer why. The reliable Messages already sent reach the peer first, then
	// Disconnected with this reason. Nothing more about the connection reaches this end. Both still arrive if this end is
	// destroyed straight after.
	virtual void Disconnect(ConnectionId connection, std::string_view reason) = 0;

	// The largest Message, in bytes, that `connection` carries whole on `lane`. It answers while the connection is
	// open, and until the Poll() after the one that returned its Disconnected, so events earlier in that batch can
	// still be handled. 0 for any other connection.
	[[nodiscard]] virtual std::size_t LargestMessage(ConnectionId connection, Lane lane) const = 0;

	// The bytes of reliable Messages sent on `connection` that this end still holds, unsent or not yet known to have
	// reached the peer's machine. It may run behind by a round trip or so, and may count a Transport's own framing. It
	// falls to 0 once everything has arrived, whether or not the peer's game loop has polled, and is 0 for a connection
	// that isn't open. The peer's Transport is what says a Message arrived, so a peer that lies there can lower it.
	[[nodiscard]] virtual std::size_t Unacknowledged(ConnectionId connection) const = 0;

	// Where the peer is, for a Transport that knows. It answers for as long as LargestMessage() does.
	[[nodiscard]] virtual std::optional<std::string> RemoteAddress(ConnectionId connection) const = 0;

	// How long since anything at all arrived from the peer's machine, for a Transport that hears it below the game loop,
	// so a peer whose loop is blocked (a long load) still counts as heard. Empty from a Transport that can't tell, and
	// for a connection that isn't open.
	[[nodiscard]] virtual std::optional<std::chrono::microseconds> SilentFor(ConnectionId /*connection*/) const {
		return std::nullopt;
	}

	// Everything that happened since the last Poll(), in the order it happened. Nothing the caller can see happens
	// between polls.
	virtual std::vector<TransportEvent> Poll() = 0;
};

// Issues the next process-wide connection id, for the Transports behind the seam. Safe from any thread.
[[nodiscard]] ConnectionId NextConnectionId();

} // namespace engine::networking
