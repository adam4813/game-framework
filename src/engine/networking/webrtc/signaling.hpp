#pragma once

// What the WebRTC Transport needs from signaling: the way the two ends of a connection pass each other what they need to
// reach one another. It carries what services/signaling/PROTOCOL.md carries. No game traffic goes this way.

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

namespace engine::networking {

// A STUN or Relay (TURN) server, as WebRTC's RTCConfiguration takes it. STUN entries have no username or credential.
struct IceServer {
	std::vector<std::string> urls;
	std::string username{};
	std::string credential{};
};

// One Client among those a listening end hears of, by the number signaling gave it. A connecting end has one other side,
// and uses 0.
using SignalPeer = std::uint32_t;

// An offer or an answer. The connecting end offers and the listening end answers.
struct SignalDescription {
	std::string kind; // "offer" or "answer"
	std::string sdp;
};

// One way the sender might be reached, sent as it is found.
struct SignalCandidate {
	std::string candidate;
	std::string mid;
};

// The STUN and Relay servers to use for connections made from now on; the list may be empty. A connecting end is sent
// this once signaling is ready for its offer, and offers then. A listening end is sent it whenever they change.
struct SignalIceServers {
	std::vector<IceServer> servers;
};

// Signaling has failed. A connecting end that isn't connected yet gives up, with `message` as the reason. A connection
// already open goes on.
struct SignalError {
	std::string code; // PROTOCOL.md's, such as "code_not_found". Empty when the socket failed or closed without one.
	std::string message;
};

struct SignalEvent {
	// The Client it is about, on a listening end. 0 on a connecting end.
	SignalPeer peer{0};
	std::variant<SignalIceServers, SignalDescription, SignalCandidate, SignalError> what;
};

// One end's signaling, given to a WebRtcTransport when it is made. Single-threaded, and polled: the Transport calls it
// from its own Poll() and other calls. An implementation delivers what the other side sent in the order it was sent.
class ISignaling {
public:
	virtual ~ISignaling() = default;

	// `peer` is 0 from a connecting end.
	virtual void Send(SignalPeer peer, const SignalDescription& description) = 0;
	virtual void Send(SignalPeer peer, const SignalCandidate& candidate) = 0;

	// Everything that arrived since the last call.
	virtual std::vector<SignalEvent> Poll() = 0;

	// The Transport needs no more of `peer`'s signaling: its connection is open, or given up. A connecting end may close
	// its signaling here.
	virtual void Finished(SignalPeer /*peer*/) {}
};

} // namespace engine::networking
