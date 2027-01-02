#include "pacing.hpp"

#include <algorithm>
#include <utility>

namespace engine::networking {

using std::chrono::microseconds;

namespace {

// The lowest round trip is kept for each of the last kPeriods periods, a minute in all.
constexpr microseconds kPeriod = std::chrono::seconds{10};
constexpr std::int64_t kPeriods = 6;
// Frames handed over at one moment are timed in runs of about this much, so that a report of some of them can be timed.
constexpr std::uint64_t kTimedRun = kPacedPieceBytes;
// The queueing that is no longer noise.
constexpr microseconds kSwamped = 4 * kTargetDelay;

bool IsSpawn(const FrameKind kind) { return kind == FrameKind::Spawn || kind == FrameKind::Bind; }

bool IsReplication(const FrameKind kind) {
	return IsSpawn(kind)
		   || kind == FrameKind::Change
		   || kind == FrameKind::Destroy
		   || kind == FrameKind::Release
		   || kind == FrameKind::Keep;
}

} // namespace

void SendQueue::Push(Entry entry) {
	queuedBytes_ += entry.bytes.size();
	queue_.push_back(std::move(entry));
}

bool SendQueue::Flush(const microseconds now, const Hand& hand) {
	bool handed = false;
	while (!queue_.empty()) {
		const Entry& entry = queue_.front();
		const std::uint64_t onTheWay = handed_ - reported_;
		// One frame may always be on its way, however large.
		if (onTheWay != 0 && onTheWay + entry.bytes.size() > window_) {
			heldBack_ = true;
			break;
		}
		hand(entry.bytes);
		Record(entry.bytes.size(), now);
		if (IsSpawn(entry.kind) && entry.last) {
			landing_.push_back({handed_, static_cast<NetworkId>(entry.about)});
		}
		queuedBytes_ -= entry.bytes.size();
		queue_.pop_front();
		handed = true;
	}
	return handed;
}

void SendQueue::SendNow(const std::span<const std::byte> frame, const microseconds now, const Hand& hand) {
	hand(frame);
	Record(frame.size(), now);
}

void SendQueue::FlushEnding(const microseconds now, const Hand& hand) {
	for (const Entry& entry : queue_) {
		if (!IsReplication(entry.kind)) {
			SendNow(entry.bytes, now, hand);
		}
	}
	queue_.clear();
	queuedBytes_ = 0;
}

void SendQueue::Record(const std::size_t bytes, const microseconds now) {
	handed_ += bytes;
	if (!sent_.empty() && sent_.back().at == now && handed_ - sent_.back().start <= kTimedRun) {
		sent_.back().end = handed_;
		return;
	}
	sent_.push_back({.start = handed_ - bytes, .end = handed_, .at = now});
}

std::optional<std::vector<NetworkId>> SendQueue::Report(const std::uint32_t received, const microseconds now) {
	// In 32 bits, so that the count may wrap: the half of them behind the last report is backward.
	const std::uint32_t more = received - static_cast<std::uint32_t>(reported_);
	std::vector<NetworkId> arrived;
	if (more == 0 || static_cast<std::int32_t>(more) < 0) {
		return arrived;
	}
	if (more > handed_ - reported_) {
		return std::nullopt;
	}
	reported_ += more;
	while (!landing_.empty() && landing_.front().end <= reported_) {
		arrived.push_back(landing_.front().id);
		landing_.pop_front();
	}
	std::optional<Sent> newest;
	while (!sent_.empty() && sent_.front().end <= reported_) {
		newest = sent_.front();
		sent_.pop_front();
	}
	if (newest) {
		Measure(*newest, now);
	}
	return arrived;
}

// Takes the round trip of the newest run reported, and at the end of a round moves the window.
void SendQueue::Measure(const Sent& newest, const microseconds now) {
	const microseconds roundTrip = now - newest.at;
	const std::int64_t period = now / kPeriod;
	if (lowest_.empty() || lowest_.back().period != period) {
		lowest_.push_back({period, roundTrip});
	}
	lowest_.back().roundTrip = std::min(lowest_.back().roundTrip, roundTrip);
	while (period - lowest_.front().period >= kPeriods) {
		lowest_.pop_front();
	}
	// Data sent before the window last changed says nothing of the new one.
	if (fixed_ || newest.end <= changedAt_) {
		return;
	}
	if (!endsAt_) {
		endsAt_ = handed_;
		best_ = roundTrip;
	}
	best_ = std::min(best_, roundTrip);
	const microseconds base = std::ranges::min(lowest_, {}, &Lowest::roundTrip).roundTrip;
	// A delay far above the target means the link has slowed: the round ends at once, without waiting for all that is
	// already queued.
	const bool swamped = roundTrip - base > kSwamped;
	if (swamped) {
		best_ = roundTrip;
	}
	else if (reported_ < *endsAt_) {
		return;
	}
	const microseconds queueing = best_ - base;
	const bool over = queueing > kTargetDelay;
	if (over && std::exchange(overBefore_, true)) {
		const auto aimed = static_cast<std::uint64_t>((base + kTargetDelay).count());
		window_ = static_cast<std::size_t>(window_ * aimed / static_cast<std::uint64_t>(best_.count()));
	}
	else if (!over) {
		overBefore_ = false;
		if (heldBack_ && roundTrip - base <= kTargetDelay) {
			window_ += window_ / 2;
		}
	}
	window_ = std::clamp(window_, kFloorWindow, kCeilingWindow);
	heldBack_ = false;
	changedAt_ = handed_;
	endsAt_.reset();
}

bool SendQueue::Unsend(const NetworkId id) {
	const auto about = static_cast<std::uint32_t>(id);
	const bool waiting = std::ranges::any_of(queue_, [about](const Entry& entry) {
		return entry.about == about && entry.first && IsSpawn(entry.kind);
	});
	if (waiting) {
		Drop(id);
	}
	return waiting;
}

void SendQueue::DropChanges(const NetworkId id, const std::uint32_t part) {
	// A frame's pieces are together, and one partly handed over has to be finished.
	bool dropping = false;
	std::erase_if(queue_, [&](const Entry& entry) {
		if (entry.about != static_cast<std::uint32_t>(id) || entry.part != part || !(dropping || entry.first)) {
			return false;
		}
		dropping = !entry.last;
		queuedBytes_ -= entry.bytes.size();
		return true;
	});
}

void SendQueue::Drop(const NetworkId id) { Drop(std::set<NetworkId>{id}); }

void SendQueue::Drop(const std::set<NetworkId>& ids) {
	std::erase_if(landing_, [&ids](const Landing& landing) { return ids.contains(landing.id); });
	std::erase_if(queue_, [this, &ids](const Entry& entry) {
		if (!ids.contains(static_cast<NetworkId>(entry.about))) {
			return false;
		}
		queuedBytes_ -= entry.bytes.size();
		return true;
	});
}

} // namespace engine::networking
