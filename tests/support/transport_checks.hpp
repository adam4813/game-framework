#pragma once

// The promises every Transport keeps, checked the same way for each. No gtest here: transport_contract.hpp runs these as
// tests, and a program that can't wait in a loop (a browser page) can drive a check one step at a time.

#include <algorithm>
#include <array>
#include <chrono>
#include <coroutine>
#include <cstddef>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "engine/networking/networking.hpp"

namespace engine::networking::checks {

// What an adapter supplies. One fixture serves one check.
class TransportFixture {
public:
	virtual ~TransportFixture() = default;

	// Called once, before any MakeConnectingEnd().
	virtual std::unique_ptr<ITransport> MakeListeningEnd() = 0;
	// An end that can reach the listening end.
	virtual std::unique_ptr<ITransport> MakeConnectingEnd() = 0;
	// What a connecting end connects to.
	virtual std::string Address() = 0;
	// The send queue of the ends it makes. A check fills it with twice as much, so keep it to a few megabytes, and at
	// least the 4 MiB of the reliable burst.
	[[nodiscard]] virtual std::size_t SendQueueBytes() const = 0;

	// Calls `met`, which polls the ends, until it returns true or the Transport has had its time.
	virtual bool PumpUntil(const std::function<bool()>& met) {
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{10};
		while (!met()) {
			if (std::chrono::steady_clock::now() > deadline) {
				return false;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds{1});
		}
		return true;
	}
};

// A check in progress. Advance() runs it to its next wait, and Answer() says how that wait ended.
class TransportCheck {
public:
	struct promise_type {
		std::function<bool()> waiting;
		bool met = false;

		TransportCheck get_return_object() {
			return TransportCheck{std::coroutine_handle<promise_type>::from_promise(*this)};
		}
		std::suspend_always initial_suspend() noexcept { return {}; }
		std::suspend_always final_suspend() noexcept { return {}; }
		void return_void() {}
		void unhandled_exception() { throw; }
	};

	explicit TransportCheck(const std::coroutine_handle<promise_type> handle) : handle(handle) {}
	TransportCheck(TransportCheck&& other) noexcept : handle(std::exchange(other.handle, {})) {}
	TransportCheck& operator=(TransportCheck&&) = delete;
	~TransportCheck() {
		if (handle) {
			handle.destroy();
		}
	}

	// The condition the check now waits for, or null when it has finished.
	const std::function<bool()>* Advance() {
		handle.resume();
		return handle.done() ? nullptr : &handle.promise().waiting;
	}
	void Answer(const bool met) { handle.promise().met = met; }

private:
	std::coroutine_handle<promise_type> handle;
};

// One end, and everything its polls have returned.
struct End {
	std::unique_ptr<ITransport> transport;
	std::vector<TransportEvent> events;

	template<typename Event>
	[[nodiscard]] std::vector<Event> Only() const {
		std::vector<Event> found;
		for (const auto& event : events) {
			if (const auto* match = std::get_if<Event>(&event)) {
				found.push_back(*match);
			}
		}
		return found;
	}
};

// A connection as both its ends name it.
struct Pair {
	ConnectionId client{};
	ConnectionId server{};
};

// What a check works with: a listening end (`server`), a first connecting end (`client`), and what went wrong.
class TransportRun {
public:
	// `co_await`ed: waits for a condition, and records a failure if it never holds.
	struct Wait {
		TransportRun& run;
		std::string what;
		std::function<bool()> met;
		std::coroutine_handle<TransportCheck::promise_type> check{};

		[[nodiscard]] bool await_ready() const noexcept { return false; }
		void await_suspend(const std::coroutine_handle<TransportCheck::promise_type> handle) {
			check = handle;
			check.promise().waiting = std::move(met);
		}
		[[nodiscard]] bool await_resume() const {
			if (!check.promise().met) {
				run.failures.push_back("gave up waiting for " + what);
			}
			return check.promise().met;
		}
	};

	explicit TransportRun(TransportFixture& fixture) :
			fixture(fixture), server(Add(fixture.MakeListeningEnd())), client(AddConnectingEnd()) {}

	End& AddConnectingEnd() { return Add(fixture.MakeConnectingEnd()); }

	// Polls every end until `met` holds.
	Wait Until(std::string what, std::function<bool()> met) {
		return {*this, std::move(what), [this, met = std::move(met)] {
					for (End& end : ends) {
						if (!end.transport) {
							continue; // a check destroyed it
						}
						for (auto& event : end.transport->Poll()) {
							end.events.push_back(std::move(event));
						}
					}
					return met();
				}};
	}

	// Connects `from` to the server and waits until both ends have seen it, filling `pair` and clearing both ends'
	// events.
	Wait Join(End& from, Pair& pair) {
		const auto connecting = from.transport->Connect(fixture.Address());
		Expect(connecting.has_value(), "Connect refused the fixture's address");
		pair.client = connecting.value_or(ConnectionId{});
		return Until("both ends to see the connection", [this, &from, &pair] {
			const auto accepted = server.Only<Accepted>();
			if (from.Only<Connected>().empty() || accepted.empty()) {
				return false;
			}
			pair.server = accepted.front().connection;
			from.events.clear();
			server.events.clear();
			return true;
		});
	}

	void Expect(const bool holds, const std::string_view what) {
		if (!holds) {
			failures.emplace_back(what);
		}
	}

	TransportFixture& fixture;
	std::deque<End> ends; // a deque, so `server` and `client` stay put
	End& server;
	End& client;
	std::vector<std::string> failures;

private:
	End& Add(std::unique_ptr<ITransport> transport) { return ends.emplace_back(End{std::move(transport), {}}); }
};

inline std::vector<std::byte> Bytes(const std::string_view text) {
	const auto* first = reinterpret_cast<const std::byte*>(text.data());
	return {first, first + text.size()};
}

inline std::string Text(const std::vector<std::byte>& bytes) {
	return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

// A Message of `size` bytes whose contents depend on `salt`, so a cut, mixed or repeated one shows.
inline std::vector<std::byte> Pattern(const std::size_t size, const std::size_t salt = 0) {
	std::vector<std::byte> message(size);
	for (std::size_t i = 0; i < size; ++i) {
		message[i] = static_cast<std::byte>((i + salt) % 251);
	}
	return message;
}

inline bool Heard(const End& end, const Lane lane) {
	return std::ranges::any_of(end.Only<Received>(), [lane](const Received& message) { return message.lane == lane; });
}

// ── the checks ──

inline TransportCheck ConnectingIsSeenAtBothEnds(TransportRun& run) {
	const auto connecting = run.client.transport->Connect(run.fixture.Address());
	run.Expect(connecting.has_value(), "Connect refused the fixture's address");
	run.Expect(!run.server.transport->Connect(run.fixture.Address()).has_value(), "a listening end connected");
	if (!co_await run.Until("Connected and Accepted", [&] {
			return !run.client.Only<Connected>().empty() && !run.server.Only<Accepted>().empty();
		})) {
		co_return;
	}
	const ConnectionId client = run.client.Only<Connected>().front().connection;
	const ConnectionId server = run.server.Only<Accepted>().front().connection;
	run.Expect(client == connecting.value_or(ConnectionId{}), "Connected named another connection than Connect did");
	run.Expect(run.server.Only<Accepted>().size() == 1, "one Connect was accepted more than once");
	for (const Lane lane : {Lane::Reliable, Lane::Unreliable}) {
		// Replication needs room to be useful; 1,000 bytes is about what a UDP datagram carries after its headers.
		run.Expect(run.client.transport->LargestMessage(client, lane) >= 1000, "a Lane's largest is under 1,000 bytes");
		run.Expect(run.server.transport->LargestMessage(server, lane) >= 1000, "a Lane's largest is under 1,000 bytes");
	}
}

inline TransportCheck BothLanesDeliverBothWays(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	run.client.transport->Send(pair.client, Lane::Reliable, Bytes("up reliable"));
	run.server.transport->Send(pair.server, Lane::Reliable, Bytes("down reliable"));

	// A real network may lose an unreliable Message, so each is sent again until a copy arrives.
	if (!co_await run.Until("a Message on each Lane at each end", [&] {
			if (!Heard(run.server, Lane::Unreliable)) {
				run.client.transport->Send(pair.client, Lane::Unreliable, Bytes("up unreliable"));
			}
			if (!Heard(run.client, Lane::Unreliable)) {
				run.server.transport->Send(pair.server, Lane::Unreliable, Bytes("down unreliable"));
			}
			return Heard(run.server, Lane::Reliable)
				   && Heard(run.server, Lane::Unreliable)
				   && Heard(run.client, Lane::Reliable)
				   && Heard(run.client, Lane::Unreliable);
		})) {
		co_return;
	}
	for (const auto& message : run.server.Only<Received>()) {
		run.Expect(message.connection == pair.server, "a Message named the wrong connection");
		run.Expect(
			Text(message.payload) == (message.lane == Lane::Reliable ? "up reliable" : "up unreliable"),
			"a Message arrived changed or on the other Lane"
		);
	}
	for (const auto& message : run.client.Only<Received>()) {
		run.Expect(message.connection == pair.client, "a Message named the wrong connection");
		run.Expect(
			Text(message.payload) == (message.lane == Lane::Reliable ? "down reliable" : "down unreliable"),
			"a Message arrived changed or on the other Lane"
		);
	}
}

inline TransportCheck TheReliableLaneKeepsOrder(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	constexpr std::size_t kMessages = 200;
	for (std::size_t i = 0; i < kMessages; ++i) {
		run.client.transport->Send(pair.client, Lane::Reliable, Bytes("message " + std::to_string(i)));
	}
	if (!co_await run.Until("every Message", [&] { return run.server.Only<Received>().size() >= kMessages; })) {
		co_return;
	}
	const auto received = run.server.Only<Received>();
	run.Expect(received.size() == kMessages, "a Message arrived twice");
	for (std::size_t i = 0; i < kMessages; ++i) {
		if (Text(received[i].payload) != "message " + std::to_string(i)) {
			run.Expect(false, "Messages arrived out of order");
			break;
		}
	}
}

inline TransportCheck EachLanesLargestMessageArrivesWhole(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	for (const Lane lane : {Lane::Reliable, Lane::Unreliable}) {
		const auto message = Pattern(run.client.transport->LargestMessage(pair.client, lane));
		if (lane == Lane::Reliable) {
			run.client.transport->Send(pair.client, lane, message);
		}
		if (!co_await run.Until("the largest Message", [&] {
				const bool arrived = !run.server.Only<Received>().empty();
				// As above: an unreliable one is sent again until a copy arrives.
				if (!arrived && lane == Lane::Unreliable) {
					run.client.transport->Send(pair.client, lane, message);
				}
				return arrived;
			})) {
			co_return;
		}
		const auto received = run.server.Only<Received>().front();
		run.Expect(received.lane == lane, "the largest Message changed Lane");
		run.Expect(received.payload == message, "the largest Message arrived changed or cut");
		run.server.events.clear();
	}
}

inline TransportCheck ALargeReliableBurstArrivesWholeAndInOrder(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	// A whole world sent to a joining Client in one go, before it polls.
	const std::size_t size = run.server.transport->LargestMessage(pair.server, Lane::Reliable);
	const std::size_t count = std::max<std::size_t>(std::size_t{4} * 1024 * 1024 / size, 2);
	for (std::size_t i = 0; i < count; ++i) {
		run.server.transport->Send(pair.server, Lane::Reliable, Pattern(size, i));
	}
	// A real network takes a while over this much, so it has its time again whenever more arrives.
	for (std::size_t arrived = 0; arrived < count; arrived = run.client.Only<Received>().size()) {
		if (!co_await run.Until("the rest of the burst", [&, arrived] {
				return run.client.Only<Received>().size() > arrived;
			})) {
			co_return;
		}
	}
	const auto received = run.client.Only<Received>();
	run.Expect(received.size() == count, "a Message arrived twice");
	for (std::size_t i = 0; i < count; ++i) {
		if (received[i].payload != Pattern(size, i)) {
			run.Expect(false, "the burst arrived changed or out of order");
			break;
		}
	}
}

inline TransportCheck ThePeerSeesADisconnectWithItsReason(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	run.server.transport->Disconnect(pair.server, "server full");
	if (!co_await run.Until("Disconnected", [&] { return !run.client.Only<Disconnected>().empty(); })) {
		co_return;
	}
	const auto gone = run.client.Only<Disconnected>().front();
	run.Expect(gone.connection == pair.client, "Disconnected named the wrong connection");
	run.Expect(gone.reason == "server full", "the reason changed on the way");
	run.Expect(run.server.Only<Disconnected>().empty(), "the end that closed was told of it");
	run.Expect(
		run.client.transport->LargestMessage(pair.client, Lane::Reliable) > 0,
		"a connection was forgotten in the Poll that reported its end"
	);
}

inline TransportCheck AReliableMessageSentJustBeforeClosingArrivesFirst(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	// As a Server refuses a Client: the refusal, and the close straight after.
	run.server.transport->Send(pair.server, Lane::Reliable, Bytes("refused"));
	run.server.transport->Disconnect(pair.server, "server full");
	if (!co_await run.Until("Disconnected", [&] { return !run.client.Only<Disconnected>().empty(); })) {
		co_return;
	}
	const auto* message = std::get_if<Received>(&run.client.events.front());
	run.Expect(message != nullptr && Text(message->payload) == "refused", "the Message didn't arrive first");
	run.Expect(run.client.events.size() == 2, "expected the Message and then Disconnected");
}

inline TransportCheck AnEndDestroyedJustAfterClosingStillDelivers(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	// As a Client leaves: the goodbye, the close, and the end gone straight after.
	run.client.transport->Send(pair.client, Lane::Reliable, Bytes("goodbye"));
	run.client.transport->Disconnect(pair.client, "left");
	run.client.transport.reset();
	if (!co_await run.Until("Disconnected", [&] { return !run.server.Only<Disconnected>().empty(); })) {
		co_return;
	}
	const auto* message = std::get_if<Received>(&run.server.events.front());
	run.Expect(message != nullptr && Text(message->payload) == "goodbye", "the Message didn't arrive first");
	run.Expect(run.server.Only<Disconnected>().front().reason == "left", "the reason was lost");
}

inline TransportCheck NothingArrivesAfterADisconnect(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	// Traffic on its way in both directions when the client closes.
	for (int i = 0; i < 20; ++i) {
		run.client.transport->Send(pair.client, Lane::Unreliable, Bytes("before closing"));
		run.server.transport->Send(pair.server, Lane::Reliable, Bytes("crossing"));
	}
	run.client.transport->Disconnect(pair.client, "quit");
	run.client.transport->Send(pair.client, Lane::Reliable, Bytes("too late"));
	if (!co_await run.Until("Disconnected", [&] { return !run.server.Only<Disconnected>().empty(); })) {
		co_return;
	}
	run.server.transport->Send(pair.server, Lane::Reliable, Bytes("too late"));
	// A Message on a second connection proves that time enough has passed for a stray one to show.
	End& other = run.AddConnectingEnd();
	const auto connecting = other.transport->Connect(run.fixture.Address());
	if (!co_await run.Until("a second connection", [&] { return !other.Only<Connected>().empty(); })) {
		co_return;
	}
	other.transport->Send(connecting.value_or(ConnectionId{}), Lane::Reliable, Bytes("marker"));
	if (!co_await run.Until("its Message", [&] {
			return std::ranges::any_of(run.server.Only<Received>(), [](const Received& message) {
				return Text(message.payload) == "marker";
			});
		})) {
		co_return;
	}
	run.Expect(run.client.events.empty(), "the end that closed heard more of the connection");
	bool gone = false;
	for (const auto& event : run.server.events) {
		if (std::holds_alternative<Disconnected>(event)) {
			gone = true;
		}
		else if (const auto* message = std::get_if<Received>(&event)) {
			run.Expect(!gone || message->connection != pair.server, "a Message arrived after Disconnected");
			run.Expect(Text(message->payload) != "too late", "a Message sent after closing arrived");
		}
	}
}

inline TransportCheck AFullSendQueueEndsTheConnectionAtBothEnds(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	const std::vector<std::byte> message(run.server.transport->LargestMessage(pair.server, Lane::Reliable));
	const std::size_t count = 2 * run.fixture.SendQueueBytes() / message.size() + 1;
	for (std::size_t i = 0; i < count; ++i) {
		run.server.transport->Send(pair.server, Lane::Reliable, message);
	}
	if (!co_await run.Until("Disconnected at both ends", [&] {
			return !run.client.Only<Disconnected>().empty() && !run.server.Only<Disconnected>().empty();
		})) {
		co_return;
	}
	run.Expect(run.client.Only<Received>().size() < count, "every Message arrived, so the queue never filled");
}

inline TransportCheck SeveralClientsAreKeptApart(TransportRun& run) {
	End& second = run.AddConnectingEnd();
	Pair first;
	Pair other;
	if (!co_await run.Join(run.client, first)) {
		co_return;
	}
	if (!co_await run.Join(second, other)) {
		co_return;
	}
	const std::array ids{first.client, first.server, other.client, other.server};
	for (std::size_t i = 0; i < ids.size(); ++i) {
		run.Expect(ids[i] != ConnectionId{}, "0 was issued as a connection id");
		run.Expect(std::ranges::count(ids, ids[i]) == 1, "two ends share a connection id");
	}
	run.server.transport->Disconnect(first.server, "kicked");
	second.transport->Send(other.client, Lane::Reliable, Bytes("still here"));
	if (!co_await run.Until("one Client gone and the other heard", [&] {
			return !run.client.Only<Disconnected>().empty() && !run.server.Only<Received>().empty();
		})) {
		co_return;
	}
	run.Expect(run.server.Only<Received>().front().connection == other.server, "a Message named the wrong Client");
	run.Expect(second.Only<Disconnected>().empty(), "closing one connection closed another");
}

// What was sent and hasn't reached the peer's machine is counted against the connection, on the reliable Lane.
inline TransportCheck WhatThePeerHasNotGotIsCounted(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	const ITransport& server = *run.server.transport;
	run.Expect(server.Unacknowledged(pair.server) == 0, "something is counted before anything was sent");
	const std::size_t size = std::min<std::size_t>(server.LargestMessage(pair.server, Lane::Reliable), 16 * 1024);
	constexpr std::size_t kMessages = 64;
	const std::size_t total = kMessages * size;
	for (std::size_t i = 0; i < kMessages; ++i) {
		run.server.transport->Send(pair.server, Lane::Reliable, Pattern(size, i));
	}
	// A real network has had no time to carry half of it yet.
	const std::size_t held = server.Unacknowledged(pair.server);
	run.Expect(held >= total / 2, "what was just sent isn't counted");
	run.Expect(held <= total + total / 4, "more is counted than was sent");
	run.Expect(server.Unacknowledged(pair.client) == 0, "it counts for a connection it doesn't have");
	if (!co_await run.Until("the count to fall to 0", [&] {
			return run.client.Only<Received>().size() == kMessages && server.Unacknowledged(pair.server) == 0;
		})) {
		co_return;
	}
	run.server.transport->Send(pair.server, Lane::Reliable, Pattern(size));
	run.server.transport->Disconnect(pair.server, "done");
	run.Expect(server.Unacknowledged(pair.server) == 0, "it counts for a closed connection");
}

struct NamedCheck {
	std::string_view name;
	TransportCheck (*check)(TransportRun&);
};

// An end may be unable to tell. One that can must say a peer it just heard from is there, and nothing of a connection
// that isn't open.
inline TransportCheck APeerJustHeardIsNotSilent(TransportRun& run) {
	Pair pair;
	if (!co_await run.Join(run.client, pair)) {
		co_return;
	}
	run.client.transport->Send(pair.client, Lane::Reliable, Bytes("here"));
	if (!co_await run.Until("the Message", [&] { return Heard(run.server, Lane::Reliable); })) {
		co_return;
	}
	const auto silent = run.server.transport->SilentFor(pair.server);
	run.Expect(!silent || *silent < std::chrono::seconds{2}, "a peer just heard from counts as silent");
	run.Expect(!run.server.transport->SilentFor(pair.client), "it answers for a connection it doesn't have");
	run.server.transport->Disconnect(pair.server, "done");
	run.Expect(!run.server.transport->SilentFor(pair.server), "it answers for a closed connection");
}

inline constexpr std::array kTransportChecks{
	NamedCheck{"ConnectingIsSeenAtBothEnds", &ConnectingIsSeenAtBothEnds},
	NamedCheck{"BothLanesDeliverBothWays", &BothLanesDeliverBothWays},
	NamedCheck{"TheReliableLaneKeepsOrder", &TheReliableLaneKeepsOrder},
	NamedCheck{"EachLanesLargestMessageArrivesWhole", &EachLanesLargestMessageArrivesWhole},
	NamedCheck{"ALargeReliableBurstArrivesWholeAndInOrder", &ALargeReliableBurstArrivesWholeAndInOrder},
	NamedCheck{"ThePeerSeesADisconnectWithItsReason", &ThePeerSeesADisconnectWithItsReason},
	NamedCheck{"AReliableMessageSentJustBeforeClosingArrivesFirst", &AReliableMessageSentJustBeforeClosingArrivesFirst},
	NamedCheck{"AnEndDestroyedJustAfterClosingStillDelivers", &AnEndDestroyedJustAfterClosingStillDelivers},
	NamedCheck{"NothingArrivesAfterADisconnect", &NothingArrivesAfterADisconnect},
	NamedCheck{"AFullSendQueueEndsTheConnectionAtBothEnds", &AFullSendQueueEndsTheConnectionAtBothEnds},
	NamedCheck{"SeveralClientsAreKeptApart", &SeveralClientsAreKeptApart},
	NamedCheck{"APeerJustHeardIsNotSilent", &APeerJustHeardIsNotSilent},
	NamedCheck{"WhatThePeerHasNotGotIsCounted", &WhatThePeerHasNotGotIsCounted},
};

// Runs a check to its end, waiting as the fixture waits, and returns what failed.
inline std::vector<std::string> RunCheck(const NamedCheck& named, TransportFixture& fixture) {
	TransportRun run(fixture);
	TransportCheck check = named.check(run);
	while (const auto* waiting = check.Advance()) {
		check.Answer(fixture.PumpUntil(*waiting));
	}
	return std::move(run.failures);
}

} // namespace engine::networking::checks
