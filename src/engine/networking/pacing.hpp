#pragma once

// Internal to the networking module: the reliable frames waiting for one Client, and how many of their bytes may be on
// their way to it at once. A Client far behind a slow link would otherwise have seconds of data queued in the
// Transport, ahead of every update.
//
// No more than a window of bytes is unconfirmed at a time. The Client reports the reliable bytes it has received, and
// each report gives a round trip, from a frame being handed to the Transport to being reported, which includes the
// time it waited in every queue on the way. The window follows that delay:
//
//   - The lowest round trip of the last minute is the link's own. What a round trip takes above it is queueing.
//   - The window is looked at once a round: when what was sent since the last look has been reported, and about a
//     round trip of it.
//   - Queueing above kTargetDelay, going by the lowest round trip of the round, two rounds running, shrinks the window
//     in proportion: window * (lowest + target) / round trip. One round alone may be the Transport's own congestion
//     control warming up (SCTP holds data back until it has), which a smaller window would only feed.
//   - No queueing above the target, going by the last round trip of the round (which has seen the queue the window
//     itself makes), with frames held back by the window, grows it by half.
//   - Queueing over four times the target means the link has slowed, and ends the round at once.
//
// It stays between kFloorWindow and kCeilingWindow and starts at kFirstWindow. The lowest round trip ages out, so a
// route that became longer doesn't hold the window down for longer than a minute.

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <set>
#include <span>
#include <vector>

#include "handshake.hpp"
#include "networking_components.hpp"

namespace engine::networking {

inline constexpr std::size_t kFirstWindow = 64 * 1024;
// Delay can't tell a queue from jitter or from a lost Message being sent again, so on a noisy link the window sits here.
// 16 KiB made a 4 MB sync on such a link take nearly four times as long as a fixed 64 KiB window; this takes half as long
// again. It is a quarter of a second of queue at 1 Mbit/s.
inline constexpr std::size_t kFloorWindow = 32 * 1024;
// Far below a Transport's send queue (64 MiB), so that pacing never overflows it.
inline constexpr std::size_t kCeilingWindow = 4 * 1024 * 1024;
inline constexpr std::chrono::milliseconds kTargetDelay{25};
// The largest piece a frame is split into, so that a slow link is never held long by one: 8 ms at 8 Mbit/s.
inline constexpr std::size_t kPacedPieceBytes = 8 * 1024;

class SendQueue {
public:
	using Hand = std::function<void(std::span<const std::byte>)>;

	// One frame, or one piece of a frame of kind `kind`. `about` is the Network Id it concerns, 0 for none, and
	// `first` and `last` say whether it begins and ends that frame.
	struct Entry {
		std::vector<std::byte> bytes;
		FrameKind kind{FrameKind::Message};
		std::uint32_t about{0};
		bool first{true};
		bool last{true};
		std::uint32_t part{0}; // the component a change is of, 0 for a frame that is no change
	};

	// A window that never moves, for tests to compare with. 0 leaves it to the delay.
	void Fix(const std::size_t window) {
		if (window != 0) {
			fixed_ = true;
			window_ = window;
		}
	}

	void Push(Entry entry);

	// Hands over what the window allows, oldest first, and says whether it handed over anything.
	bool Flush(std::chrono::microseconds now, const Hand& hand);

	// A frame that doesn't wait behind the queue. It counts as bytes on their way, as the Client counts it.
	void SendNow(std::span<const std::byte> frame, std::chrono::microseconds now, const Hand& hand);

	// As a Session ends: everything of replication is forgotten, and the rest is handed over at once, so that a
	// goodbye is never held up.
	void FlushEnding(std::chrono::microseconds now, const Hand& hand);

	// The Client has received `received` reliable bytes, counted in 32 bits. One less than it said before, which an
	// unreliable report overtaken by a later one is, is ignored. Returns the Network Ids whose Spawn or Bind it now has
	// all of, or nothing for one of more than was handed over, which no honest Client sends.
	std::optional<std::vector<NetworkId>> Report(std::uint32_t received, std::chrono::microseconds now);

	// Removes everything queued about `id` if none of its Spawn or Bind has been handed over, and says whether it did.
	bool Unsend(NetworkId id);

	// Removes the queued changes of one component of `id` that have not begun to be handed over.
	void DropChanges(NetworkId id, std::uint32_t part);

	// Removes everything queued about `id`, or about any of `ids`, and waits no longer to hear that they arrived.
	void Drop(NetworkId id);
	void Drop(const std::set<NetworkId>& ids);

	[[nodiscard]] bool Empty() const { return queue_.empty(); }
	// The bytes that wait to be handed over, for a limit on a Client that can't keep up.
	[[nodiscard]] std::size_t QueuedBytes() const { return queuedBytes_; }

private:
	// A run of bytes handed over at one moment.
	struct Sent {
		std::uint64_t start{0};
		std::uint64_t end{0}; // of all bytes handed over, these included
		std::chrono::microseconds at{0};
	};
	struct Landing {
		std::uint64_t end{0};
		NetworkId id{NetworkId::None};
	};
	struct Lowest {
		std::int64_t period{0};
		std::chrono::microseconds roundTrip{0};
	};

	void Record(std::size_t bytes, std::chrono::microseconds now);
	void Measure(const Sent& newest, std::chrono::microseconds now);

	std::deque<Entry> queue_;
	std::size_t queuedBytes_{0};
	std::deque<Sent> sent_;
	std::deque<Landing> landing_;
	std::uint64_t handed_{0};
	std::uint64_t reported_{0};

	std::size_t window_{kFirstWindow};
	bool fixed_{false};
	bool heldBack_{false};      // frames have waited for the window since it last changed
	std::deque<Lowest> lowest_; // the lowest round trip of each recent period
	// The round being measured: it begins with the first report of data sent after `changedAt_`, and ends once the data
	// sent by then (`endsAt_`) is reported.
	std::uint64_t changedAt_{0};
	std::optional<std::uint64_t> endsAt_;
	std::chrono::microseconds best_{0};
	bool overBefore_{false}; // the last round was over the target
};

} // namespace engine::networking
