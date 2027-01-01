// The in-memory Transport against the shared Transport checks, bare and behind a Network Conditioner.

#include <chrono>
#include <memory>
#include <string>

#include "transport_contract.hpp"

namespace engine::networking::checks {
namespace {

using std::chrono::microseconds;
using std::chrono::milliseconds;

class InMemoryFixture : public TransportFixture {
public:
	std::unique_ptr<ITransport> MakeListeningEnd() override {
		auto listening = std::make_unique<InMemoryTransport>(InMemorySettings{.sendQueueBytes = kSendQueueBytes});
		listener = listening.get();
		return listening;
	}
	std::unique_ptr<ITransport> MakeConnectingEnd() override { return listener->MakeConnectingEnd(); }
	std::string Address() override { return "memory"; }
	[[nodiscard]] std::size_t SendQueueBytes() const override { return kSendQueueBytes; }

	// Nothing takes time in memory, so a count of polls is the deadline.
	bool PumpUntil(const std::function<bool()>& met) override {
		for (int attempt = 0; attempt < 1000; ++attempt) {
			if (met()) {
				return true;
			}
			now += milliseconds{1};
		}
		return false;
	}

protected:
	static constexpr std::size_t kSendQueueBytes = std::size_t{8} * 1024 * 1024;

	InMemoryTransport* listener = nullptr;
	// Stepped by 1 ms a poll, for the Network Conditioners.
	microseconds now{0};
};

// Every end behind a Network Conditioner.
template <int LagMs, int JitterMs>
class ConditionedFixture : public InMemoryFixture {
public:
	std::unique_ptr<ITransport> MakeListeningEnd() override { return Condition(InMemoryFixture::MakeListeningEnd()); }
	std::unique_ptr<ITransport> MakeConnectingEnd() override { return Condition(InMemoryFixture::MakeConnectingEnd()); }

private:
	std::unique_ptr<ITransport> Condition(std::unique_ptr<ITransport> end) {
		return std::make_unique<NetworkConditioner>(
			std::move(end),
			ConditionerSettings{.lag = milliseconds{LagMs}, .jitter = milliseconds{JitterMs}},
			[this] { return now; },
			++seed
		);
	}

	std::uint64_t seed = 0;
};

using Unconditioned = ConditionedFixture<0, 0>;
using Lagging = ConditionedFixture<100, 20>;

ADD_TO_TRANSPORT_CONTRACT(InMemory, InMemoryFixture);
ADD_TO_TRANSPORT_CONTRACT(Conditioner, Unconditioned);
ADD_TO_TRANSPORT_CONTRACT(LaggingConditioner, Lagging);

} // namespace
} // namespace engine::networking::checks
