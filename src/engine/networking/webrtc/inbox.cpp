#include "inbox.hpp"

#include <utility>

namespace engine::networking::webrtc {

namespace {

// The shortest time between two answers to a ping, so a peer that floods them can't fill the send queue with answers.
constexpr std::chrono::milliseconds kPongSpacing{100};
constexpr std::size_t kMostEchoes = 64;

} // namespace

Inbox::Inbox(const InboxLimits& limits) : limits(limits) {}

void Inbox::Stamp() { heard = std::chrono::steady_clock::now().time_since_epoch().count(); }

void Inbox::Break(const std::string_view why) {
	if (!broken) {
		broken.emplace(why);
		// Nothing of it will be delivered.
		waiting.unreliable.clear();
		waiting.reliable.clear();
		reliableBytes = 0;
		unreliableBytes = 0;
	}
}

void Inbox::OnDescription(SignalDescription description) {
	const std::lock_guard lock(mutex);
	waiting.signals.emplace_back(std::move(description));
}

void Inbox::OnCandidate(SignalCandidate candidate) {
	const std::lock_guard lock(mutex);
	waiting.signals.emplace_back(std::move(candidate));
}

void Inbox::OnOpen(const Lane lane) {
	Stamp();
	const std::lock_guard lock(mutex);
	open[static_cast<std::size_t>(lane)] = true;
}

void Inbox::OnMessage(const Lane lane, const std::span<const std::byte> payload) {
	Stamp();
	const std::lock_guard lock(mutex);
	if (broken) {
		return;
	}
	// A Message the library cut short is still longer than this, since its limit is set above.
	if (payload.size() > (lane == Lane::Reliable ? limits.largestReliable : limits.largestUnreliable)) {
		Break("it sent a Message that is too large");
		return;
	}
	if (lane == Lane::Reliable) {
		reliableBytes += payload.size();
		waiting.reliable.emplace_back(Payload(payload.begin(), payload.end()));
		if (reliableBytes > limits.reliableBytes || waiting.reliable.size() > limits.reliableMessages) {
			Break("too much was waiting to be received");
		}
		return;
	}
	unreliableBytes += payload.size();
	waiting.unreliable.emplace_back(payload.begin(), payload.end());
	while (unreliableBytes > limits.unreliableBytes || waiting.unreliable.size() > limits.unreliableMessages) {
		unreliableBytes -= waiting.unreliable.front().size();
		waiting.unreliable.pop_front();
	}
}

std::optional<std::string> Inbox::OnText(const std::string_view text) {
	Stamp();
	const std::lock_guard lock(mutex);
	if (text.empty() || text.size() > kLargestReason + 1) {
		Break("it sent something that isn't a Message");
		return std::nullopt;
	}
	switch (text.front()) {
	case kPing:
	{
		const auto now = std::chrono::steady_clock::now();
		if (now - lastPong < kPongSpacing) {
			return std::nullopt;
		}
		lastPong = now;
		return kPong + std::string(text.substr(1));
	}
	case kPong:
		// Bounded, as a peer may send any number.
		if (echoes.size() < kMostEchoes) {
			echoes.emplace_back(text.substr(1));
		}
		return std::nullopt;
	case kGoodbyeAcknowledged: acknowledged = true; return std::nullopt;
	case kGoodbye:
		if (saidGoodbye) {
			return std::nullopt;
		}
		saidGoodbye = true;
		waiting.reliable.emplace_back(Goodbye{std::string(text.substr(1))});
		return std::string{kGoodbyeAcknowledged};
	default: Break("it sent something that isn't a Message"); return std::nullopt;
	}
}

void Inbox::OnViolation(const std::string_view what) {
	const std::lock_guard lock(mutex);
	Break(what);
}

void Inbox::OnClosed(const std::string_view reason, const DisconnectKind kind) {
	const std::lock_guard lock(mutex);
	if (!closed) {
		closed = Ended{std::string(reason), kind};
		waiting.reliable.emplace_back(*closed);
	}
}

Inbox::Taken Inbox::Take(const bool messages) {
	const std::lock_guard lock(mutex);
	if (messages) {
		reliableBytes = 0;
		unreliableBytes = 0;
		return std::exchange(waiting, {});
	}
	return {.signals = std::exchange(waiting.signals, {}), .unreliable = {}, .reliable = {}};
}

bool Inbox::Open() const {
	const std::lock_guard lock(mutex);
	return open[0] && open[1];
}

std::optional<std::string> Inbox::Broken() const {
	const std::lock_guard lock(mutex);
	return broken;
}

std::optional<Ended> Inbox::Closed() const {
	const std::lock_guard lock(mutex);
	return closed;
}

std::vector<std::string> Inbox::TakeEchoes() {
	const std::lock_guard lock(mutex);
	return std::exchange(echoes, {});
}

bool Inbox::Acknowledged() const {
	const std::lock_guard lock(mutex);
	return acknowledged;
}

std::chrono::steady_clock::time_point Inbox::Heard() const {
	return std::chrono::steady_clock::time_point{std::chrono::steady_clock::duration{heard.load()}};
}

} // namespace engine::networking::webrtc
