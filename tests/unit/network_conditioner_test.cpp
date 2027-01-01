// A Network Conditioner's run over a bad network: it repeats from its seed, and only the unreliable Lane loses.

#include <algorithm>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <gtest/gtest.h>

#include "transport_checks.hpp"

namespace {

using namespace engine::networking;
using checks::Bytes;
using checks::Text;
using std::chrono::microseconds;
using std::chrono::milliseconds;

// One Message as the far end saw it, and how long it took.
struct Arrival {
	Lane lane;
	int sequence;
	int delayMs;

	bool operator==(const Arrival&) const = default;
};

// Sends `messages` on each Lane through a Network Conditioner, one every 10 ms, on a clock stepped 1 ms at a time, and
// returns what the far end got, in order.
std::vector<Arrival> SendThrough(const ConditionerSettings settings, const std::uint64_t seed, const int messages) {
	InMemoryTransport server;
	microseconds now{0};
	NetworkConditioner client(server.MakeConnectingEnd(), settings, [&now] { return now; }, seed);
	const ConnectionId connection = *client.Connect("memory");

	std::vector<Arrival> arrivals;
	const int sending = messages * 10;
	for (int ms = 1; ms < sending + 2000; ++ms) {
		now = milliseconds{ms};
		client.Poll();
		if (ms % 10 == 0 && ms <= sending) {
			const std::string stamp = std::to_string(ms);
			client.Send(connection, Lane::Reliable, Bytes(stamp));
			client.Send(connection, Lane::Unreliable, Bytes(stamp));
		}
		for (const auto& event : server.Poll()) {
			if (const auto* message = std::get_if<Received>(&event)) {
				const int sentAt = std::stoi(Text(message->payload));
				arrivals.push_back({message->lane, sentAt / 10, ms - sentAt});
			}
		}
	}
	return arrivals;
}

std::vector<Arrival> OnLane(const std::vector<Arrival>& arrivals, const Lane lane) {
	std::vector<Arrival> found;
	std::ranges::copy_if(arrivals, std::back_inserter(found), [&](const Arrival& a) { return a.lane == lane; });
	return found;
}

constexpr ConditionerSettings kBadNetwork{.lag = milliseconds{100}, .jitter = milliseconds{20}, .lossPercent = 10.0F};

TEST(NetworkConditioner, TheSameSeedGivesTheSameRun) {
	const auto first = SendThrough(kBadNetwork, 1234, 500);

	EXPECT_EQ(first, SendThrough(kBadNetwork, 1234, 500));
	EXPECT_NE(first, SendThrough(kBadNetwork, 99, 500));
	// Written down from one run, so that a platform that computes the run another way fails here.
	const std::vector<Arrival> expected{
		{Lane::Unreliable, 2, 98},
		{Lane::Unreliable, 3, 100},
		{Lane::Reliable, 1, 584},
		{Lane::Reliable, 2, 574},
		{Lane::Reliable, 3, 564},
		{Lane::Reliable, 4, 599},
		{Lane::Reliable, 5, 589},
		{Lane::Reliable, 6, 579},
	};
	EXPECT_EQ(
		SendThrough({.lag = milliseconds{100}, .jitter = milliseconds{20}, .lossPercent = 30.0F}, 42, 6),
		expected
	);
}

TEST(NetworkConditioner, OnlyTheUnreliableLaneLosesOrReorders) {
	const auto arrivals = SendThrough(kBadNetwork, 1234, 1000);
	const auto reliable = OnLane(arrivals, Lane::Reliable);
	const auto unreliable = OnLane(arrivals, Lane::Unreliable);

	ASSERT_EQ(reliable.size(), 1000U);
	for (int i = 0; i < 1000; ++i) {
		ASSERT_EQ(reliable[i].sequence, i + 1);
	}
	// A lost reliable Message is sent again after more than a round trip.
	EXPECT_GT(std::ranges::max(reliable, {}, &Arrival::delayMs).delayMs, 300);
	// About 10 % lost.
	EXPECT_NEAR(static_cast<double>(unreliable.size()), 900.0, 30.0);
	EXPECT_FALSE(std::ranges::is_sorted(unreliable, {}, &Arrival::sequence));
}

// The peer's close has no lag of its own, so it overtakes the unreliable Message sent before it.
TEST(NetworkConditioner, NothingHeldArrivesAfterTheDisconnect) {
	InMemoryTransport server;
	microseconds now{0};
	NetworkConditioner client(server.MakeConnectingEnd(), {.lag = milliseconds{100}}, [&now] { return now; }, 1);
	const ConnectionId connection = *client.Connect("memory");
	const auto joined = server.Poll();
	ASSERT_EQ(joined.size(), 1U);
	client.Poll();

	const ConnectionId theirs = std::get<Accepted>(joined.front()).connection;
	server.Send(theirs, Lane::Unreliable, Bytes("stale"));
	server.Disconnect(theirs, "gone");

	std::vector<TransportEvent> events;
	for (int ms = 1; ms < 500; ++ms) {
		now = milliseconds{ms};
		for (auto& event : client.Poll()) {
			events.push_back(std::move(event));
		}
	}
	ASSERT_EQ(events.size(), 1U);
	EXPECT_EQ(std::get<Disconnected>(events.front()).connection, connection);
}

// At 10 bytes a millisecond a Message of 1000 bytes takes 100 ms, and the queue holds two and a half.
TEST(NetworkConditioner, AtASpeedLimitReliableMessagesWaitAndUnreliableOnesOverTheQueueAreLost) {
	InMemoryTransport server;
	microseconds now{0};
	NetworkConditioner
		client(server.MakeConnectingEnd(), {.bytesPerSecond = 10'000, .queueBytes = 2500}, [&now] { return now; }, 1);
	const ConnectionId connection = *client.Connect("memory");
	client.Poll();
	server.Poll();
	const auto message = Bytes(std::string(1000, 'x'));
	for (const Lane lane : {Lane::Unreliable, Lane::Reliable}) {
		for (int i = 0; i < 4; ++i) {
			client.Send(connection, lane, message);
		}
	}

	std::vector<std::pair<Lane, int>> arrived;
	for (int ms = 1; ms <= 1000; ++ms) {
		now = milliseconds{ms};
		client.Poll();
		for (const auto& event : server.Poll()) {
			if (const auto* received = std::get_if<Received>(&event)) {
				arrived.emplace_back(received->lane, ms);
			}
		}
	}

	const std::vector<std::pair<Lane, int>> expected{
		{Lane::Unreliable, 100},
		{Lane::Unreliable, 200},
		{Lane::Reliable, 300},
		{Lane::Reliable, 400},
		{Lane::Reliable, 500},
		{Lane::Reliable, 600},
	};
	EXPECT_EQ(arrived, expected);
}

} // namespace
