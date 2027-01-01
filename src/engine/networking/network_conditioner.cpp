#include "network_conditioner.hpp"

#include <algorithm>
#include <cassert>

namespace engine::networking {

using std::chrono::microseconds;

namespace {

// How long past a round trip a lost reliable Message waits before it is sent again.
constexpr microseconds kResendMargin = std::chrono::milliseconds{50};
// So that total loss delays a reliable Message rather than hang.
constexpr int kMostResends = 8;

constexpr std::size_t Index(const Lane lane) { return static_cast<std::size_t>(lane); }

ConnectionId ConnectionOf(const TransportEvent& event) {
	return std::visit([](const auto& e) { return e.connection; }, event);
}

} // namespace

NetworkConditioner::NetworkConditioner(
	std::unique_ptr<ITransport> inner,
	const ConditionerSettings settings,
	ConditionerClock clock,
	const std::uint64_t seed
) : inner(std::move(inner)), settings(settings), clock(std::move(clock)), rng{.seed = seed} {}

NetworkConditioner::~NetworkConditioner() { Release(microseconds::max()); }

std::expected<ConnectionId, std::string> NetworkConditioner::Connect(const std::string_view address) {
	return inner->Connect(address);
}

void NetworkConditioner::Send(
	const ConnectionId connection,
	const Lane lane,
	const std::span<const std::byte> payload
) {
	if (!peers.contains(connection)) {
		return;
	}
	assert(payload.size() <= LargestMessage(connection, lane));
	if (lane == Lane::Unreliable && Loses()) {
		return;
	}
	const auto onLink = Enter(busyOut, connection, lane, payload.size(), clock());
	if (!onLink) {
		return;
	}
	microseconds due = DeliveryTime(*onLink, lane);
	if (lane == Lane::Reliable) {
		due = std::max(due, reliableOut[connection]);
		reliableOut[connection] = due;
	}
	leaving.emplace(
		HoldKey{due, held++},
		Received{connection, lane, std::vector<std::byte>(payload.begin(), payload.end())}
	);
}

void NetworkConditioner::Disconnect(const ConnectionId connection, const std::string_view reason) {
	if (!closed.insert(connection).second) {
		return;
	}
	const microseconds due = std::max(clock(), reliableOut[connection]);
	leaving.emplace(HoldKey{due, held++}, Disconnected{connection, std::string(reason)});
	peers.erase(connection);
	std::erase_if(arriving, [&](const auto& entry) { return ConnectionOf(entry.second.event) == connection; });
}

std::size_t NetworkConditioner::LargestMessage(const ConnectionId connection, const Lane lane) const {
	const auto found = peers.find(connection);
	return found != peers.end() ? found->second.largest[Index(lane)] : 0;
}

std::size_t NetworkConditioner::Unacknowledged(const ConnectionId connection) const {
	if (!peers.contains(connection)) {
		return 0;
	}
	std::size_t held = inner->Unacknowledged(connection);
	for (const auto& [key, entry] : leaving) {
		const auto* message = std::get_if<Received>(&entry);
		if (message != nullptr && message->connection == connection && message->lane == Lane::Reliable) {
			held += message->payload.size();
		}
	}
	return held;
}

std::optional<std::string> NetworkConditioner::RemoteAddress(const ConnectionId connection) const {
	const auto found = peers.find(connection);
	return found != peers.end() ? found->second.address : std::nullopt;
}

std::optional<std::chrono::microseconds> NetworkConditioner::SilentFor(const ConnectionId connection) const {
	return peers.contains(connection) ? inner->SilentFor(connection) : std::nullopt;
}

std::vector<TransportEvent> NetworkConditioner::Poll() {
	for (const ConnectionId connection : ended) {
		peers.erase(connection);
	}
	ended.clear();

	const microseconds now = clock();
	Release(now);
	for (auto& event : inner->Poll()) {
		Hold(std::move(event), now);
	}

	std::vector<TransportEvent> delivered;
	while (!arriving.empty() && arriving.begin()->first.first <= now) {
		auto [event, peer] = std::move(arriving.begin()->second);
		arriving.erase(arriving.begin());
		const ConnectionId connection = ConnectionOf(event);
		if (std::holds_alternative<Connected>(event) || std::holds_alternative<Accepted>(event)) {
			peers[connection] = std::move(peer);
		}
		else if (std::holds_alternative<Disconnected>(event)) {
			ended.push_back(connection);
			// An unreliable Message still held would arrive after the disconnect.
			std::erase_if(arriving, [&](const auto& entry) { return ConnectionOf(entry.second.event) == connection; });
		}
		delivered.push_back(std::move(event));
	}
	return delivered;
}

std::optional<microseconds> NetworkConditioner::Enter(
	Links& links,
	const ConnectionId connection,
	const Lane lane,
	const std::size_t bytes,
	const microseconds now
) {
	if (settings.bytesPerSecond == 0) {
		return now;
	}
	microseconds& free = links[connection];
	free = std::max(free, now);
	const auto size = static_cast<std::uint64_t>(bytes);
	const std::uint64_t waiting =
		static_cast<std::uint64_t>((free - now).count()) * settings.bytesPerSecond / 1'000'000;
	if (lane == Lane::Unreliable && settings.queueBytes != 0 && waiting + size > settings.queueBytes) {
		return std::nullopt;
	}
	free += microseconds{size * 1'000'000 / settings.bytesPerSecond};
	return free;
}

microseconds NetworkConditioner::DeliveryTime(const microseconds now, const Lane lane) {
	// Whole microseconds throughout: float rounding differs between compilers, and the run must not.
	microseconds delay = settings.lag;
	if (const microseconds jitter = settings.jitter; jitter.count() > 0) {
		const auto span = static_cast<std::uint64_t>(jitter.count()) * 2 + 1;
		delay += microseconds{static_cast<microseconds::rep>(rng.Next() % span)} - jitter;
	}
	delay = std::max(delay, microseconds{0});
	if (lane == Lane::Reliable) {
		for (int resend = 0; resend < kMostResends && Loses(); ++resend) {
			delay += 2 * microseconds{settings.lag} + kResendMargin;
		}
	}
	return now + delay;
}

bool NetworkConditioner::Loses() { return rng.Chance(settings.lossPercent / 100.0F); }

void NetworkConditioner::Hold(TransportEvent event, const microseconds now) {
	const ConnectionId connection = ConnectionOf(event);
	if (closed.contains(connection)) {
		return;
	}
	const auto* message = std::get_if<Received>(&event);
	const bool reliable = message == nullptr || message->lane == Lane::Reliable;
	if (!reliable && Loses()) {
		return;
	}
	// Connection events have no lag of their own.
	microseconds due = now;
	if (message != nullptr) {
		const auto onLink = Enter(busyIn, connection, message->lane, message->payload.size(), now);
		if (!onLink) {
			return;
		}
		due = DeliveryTime(*onLink, message->lane);
	}
	if (reliable) {
		due = std::max(due, reliableIn[connection]);
		reliableIn[connection] = due;
	}
	Peer peer;
	if (std::holds_alternative<Connected>(event) || std::holds_alternative<Accepted>(event)) {
		peer = {
			.largest =
				{inner->LargestMessage(connection, Lane::Reliable),
				 inner->LargestMessage(connection, Lane::Unreliable)},
			.address = inner->RemoteAddress(connection),
		};
	}
	arriving.emplace(HoldKey{due, held++}, Arriving{std::move(event), std::move(peer)});
}

void NetworkConditioner::Release(const microseconds now) {
	while (!leaving.empty() && leaving.begin()->first.first <= now) {
		auto entry = leaving.extract(leaving.begin());
		if (const auto* message = std::get_if<Received>(&entry.mapped())) {
			inner->Send(message->connection, message->lane, message->payload);
		}
		else {
			const auto& close = std::get<Disconnected>(entry.mapped());
			inner->Disconnect(close.connection, close.reason);
		}
	}
}

} // namespace engine::networking
