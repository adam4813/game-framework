#include "device_loss_policy.hpp"

namespace engine::gfx {

void DeviceLossPolicy::Lost(const double now) {
	losses_.push_back(now);
	while (losses_.front() <= now - kLossWindow) {
		losses_.pop_front();
	}
	if (static_cast<int>(losses_.size()) > kMaxLosses) {
		failed_ = true;
	}
	failedAttempts_ = 0;
	nextAttempt_ = now;
}

void DeviceLossPolicy::AttemptFailed(const double now) {
	if (++failedAttempts_ >= kMaxAttempts) {
		failed_ = true;
	}
	nextAttempt_ = now + kRetryDelay;
}

void DeviceLossPolicy::Recovered() { failedAttempts_ = 0; }

DeviceLossPolicy::Step DeviceLossPolicy::Next(const double now) const {
	if (failed_) {
		return Step::Fail;
	}
	return now >= nextAttempt_ ? Step::Attempt : Step::Wait;
}

} // namespace engine::gfx
