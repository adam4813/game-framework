#pragma once

#include <cstdint>
#include <deque>

namespace engine::gfx {

// When to try to get a lost GPU device back, and when to give up (#149, section 9, "Recovery failure"). Times are
// seconds on any steady clock. CPU only, so it builds and tests without WebGPU.
//
// A loss is tried again at once; a failed attempt waits kRetryDelay before the next; the kMaxAttempts-th failed
// attempt gives up. More than kMaxLosses losses within kLossWindow give up too, whatever the attempts did: a device
// that keeps coming back only to be lost again isn't worth chasing. Giving up is final.
class DeviceLossPolicy {
public:
	static constexpr int kMaxAttempts = 3;
	static constexpr double kRetryDelay = 1.0;
	static constexpr int kMaxLosses = 3;
	static constexpr double kLossWindow = 60.0;

	enum class Step : uint8_t {
		Attempt, // try to start a new device now
		Wait,    // not yet: the last attempt failed less than kRetryDelay ago
		Fail,    // give up: rendering stops
	};

	// The device was lost at `now`.
	void Lost(double now);
	// The attempt made at `now` found no device.
	void AttemptFailed(double now);
	// An attempt found a device: the loss is over.
	void Recovered();

	// What to do at `now`, while a loss isn't over.
	[[nodiscard]] Step Next(double now) const;

private:
	std::deque<double> losses_; // when the device was lost, within kLossWindow of the newest
	int failedAttempts_{0};
	double nextAttempt_{0.0};
	bool failed_{false};
};

} // namespace engine::gfx
