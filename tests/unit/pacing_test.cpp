// A Full Sync on a slow link: how long it takes, and what it does to everyone's updates meanwhile. Whole worlds on a
// test clock, and only what the worlds show. Time is counted in Frames of a sixtieth of a second.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/spatial/spatial_components.hpp"
#include "engine_testing/networking/network_test_worlds.hpp"

using engine_testing::NetworkTestWorlds;
namespace networking = engine::networking;

namespace {

using namespace std::chrono_literals;

constexpr std::uint64_t kEightMegabits = 1'000'000; // bytes a second
constexpr std::uint64_t kHundredMegabits = 12'500'000;

// A few KB each, sent whole in the Full Sync, so that 400 of them are 4 MB.
struct Cargo {
	std::string bytes;
	bool operator==(const Cargo&) const = default;
};
constexpr std::size_t kCargoBytes = 10 * 1024;

// The Frame the Server wrote it in, so that a Client can tell how old what it shows is.
struct Beat {
	int frame{0};
};

// A Message of the game's, which keeps its order with what is synced.
struct Note {
	int number{0};
};
struct Heard {
	int notes{0};
};

void Game(engine::EngineContext& context) {
	flecs::world& world = *context.GetWorld();
	world.component<Cargo>().member(&Cargo::bytes, "bytes");
	world.component<Beat>().member(&Beat::frame, "frame");
	world.component<Note>().member(&Note::number, "number");
	world.component<Heard>();
	world.set<Heard>({});
	EXPECT_TRUE(networking::RegisterReplicated<Cargo>(world, {.delivery = networking::Delivery::Ordered}));
	EXPECT_TRUE(networking::RegisterReplicated<Beat>(world));
	EXPECT_TRUE(
		networking::RegisterMessage<Note>(world, {.onClient = [](const flecs::world& stage, const Note&, const auto&) {
											  ++stage.get_mut<Heard>().notes;
										  }})
	);
	world.prefab("Crate").add<networking::Replicated>();
}

// A Server with a clock entity that changes every Frame, and `cargos` entities of kCargoBytes each behind it.
struct Sync {
	NetworkTestWorlds worlds{Game};
	flecs::world& server = worlds.Server();
	std::shared_ptr<networking::InMemoryTransport> listener = std::make_shared<networking::InMemoryTransport>();
	flecs::entity clock = Spawn().set<Beat>({});
	std::vector<flecs::entity> cargo;
	int frame{0};

	explicit Sync(const int cargos, const std::size_t fixedWindow = 0) {
		for (int i = 0; i < cargos; ++i) {
			cargo.push_back(Spawn().set<Cargo>({std::string(kCargoBytes, 'c')}));
		}
		worlds.Host({.transports = {listener}, .fixedPacingWindow = fixedWindow});
	}

	flecs::entity Spawn() { return server.entity().is_a(server.lookup("Crate")); }

	// A Client joining over a link of its own, which the test can change.
	struct Joiner {
		flecs::world* world;
		networking::NetworkConditioner* link;
	};
	Joiner Join(const networking::ConditionerSettings& settings) {
		auto link = std::make_shared<networking::NetworkConditioner>(
			listener->MakeConnectingEnd(),
			settings,
			[this] { return server.get<networking::NetworkClock>().now(); },
			std::uint64_t{7}
		);
		flecs::world& world = worlds.AddWorld();
		networking::Join(world, {link});
		EXPECT_TRUE(worlds.StepUntil([&] {
			return world.get<networking::NetworkStatus>().progress == networking::JoinProgress::Joined;
		}));
		networking::ReportLevelReady(world, world.get<networking::NetworkStatus>().levelNumber);
		return {&world, link.get()};
	}

	void Step() {
		clock.set<Beat>({++frame});
		worlds.Step();
	}

	// How old the clock a Client shows is, or -1 before it shows one.
	[[nodiscard]] int Age(const flecs::world& client) const {
		int age = -1;
		client.each([&](const Beat& beat) { age = frame - beat.frame; });
		return age;
	}

	[[nodiscard]] static int Whole(const flecs::world& client) {
		int whole = 0;
		client.each([&](const Cargo& c) { whole += c.bytes.size() == kCargoBytes ? 1 : 0; });
		return whole;
	}

	// Steps until the Client has all the cargo, and returns the Frames that took. `worst` is the oldest its clock was.
	int Finish(
		const flecs::world& client,
		int* worst = nullptr,
		const flecs::world* other = nullptr,
		int* theirs = nullptr
	) {
		int frames = 0;
		while (Whole(client) < static_cast<int>(cargo.size()) && frames < 3000) {
			Step();
			++frames;
			if (worst != nullptr) {
				*worst = std::max(*worst, Age(client));
			}
			if (other != nullptr) {
				*theirs = std::max(*theirs, Age(*other));
			}
		}
		return frames;
	}
};

constexpr networking::ConditionerSettings kSlow{
	.lag = 20ms,
	.bytesPerSecond = kEightMegabits,
	.queueBytes = 256 * 1024
};

// 150 ms: 20 ms on the link, 25 ms of queueing that pacing aims for, 33 ms between sends, and a Frame at each end, with
// as much again to spare for a window that overshoots before it settles. Unpaced, the same sync holds updates back for
// 4 seconds.
constexpr int kLimitFrames = 9;

TEST(Pacing, AFullSyncOnASlowLinkHoldsNobodysUpdatesBack) {
	Sync sync{400}; // 4 MB
	const auto first = sync.Join(kSlow);
	sync.Finish(*first.world);

	const auto joiner = sync.Join(kSlow);
	int worst = 0;
	int others = 0;
	const int frames = sync.Finish(*joiner.world, &worst, first.world, &others);

	std::printf("4 MB at 8 Mbit/s: %d Frames, worst age %d (joiner) %d (other)\n", frames, worst, others);
	// 4 MB takes 4.2 s on this link at full speed, 252 Frames: pacing may use no more than a quarter longer.
	EXPECT_LE(frames, 315);
	EXPECT_LE(worst, kLimitFrames);
	EXPECT_GE(sync.Age(*joiner.world), 0);
	EXPECT_LE(others, kLimitFrames);
}

TEST(Pacing, OnAFasterLongerLinkTheWindowGrows) {
	constexpr networking::ConditionerSettings kLong{.lag = 100ms, .bytesPerSecond = kHundredMegabits};
	Sync paced{400};
	const auto first = paced.Join(kLong);
	const int pacedFrames = paced.Finish(*first.world);

	Sync fixed{400, 64 * 1024};
	const auto second = fixed.Join(kLong);
	const int fixedFrames = fixed.Finish(*second.world);

	std::printf("4 MB at 100 Mbit/s, 100 ms: paced %d Frames, fixed 64 KB %d\n", pacedFrames, fixedFrames);
	// 64 KB a round trip of 200 ms is 13 s. A window that grows takes under half.
	EXPECT_LT(pacedFrames * 2, fixedFrames);
}

// Jitter and resent Messages raise the round trip as a queue does, so the window comes down without cause. Its floor
// bounds what that costs.
TEST(Pacing, ANoisyLinkDoesNotStarveASync) {
	constexpr networking::ConditionerSettings kNoisy{
		.lag = 40ms,
		.jitter = 35ms,
		.lossPercent = 5.0F,
		.bytesPerSecond = kEightMegabits,
		.queueBytes = 256 * 1024,
	};
	Sync paced{400};
	const auto first = paced.Join(kNoisy);
	const int pacedFrames = paced.Finish(*first.world);

	Sync fixed{400, 64 * 1024};
	const auto second = fixed.Join(kNoisy);
	const int fixedFrames = fixed.Finish(*second.world);

	std::printf("4 MB on a noisy link: paced %d Frames, fixed 64 KB %d\n", pacedFrames, fixedFrames);
	EXPECT_EQ(paced.Whole(*first.world), 400);
	// Under twice the fixed window's time; a floor of 16 KB took nearly four times.
	EXPECT_LT(pacedFrames, fixedFrames * 2);
}

TEST(Pacing, WhenTheLinkSlowsTheWindowShrinks) {
	Sync sync{1200}; // 12 MB, so that the sync is still going long after the link has slowed
	const auto joiner = sync.Join({.lag = 20ms, .bytesPerSecond = kHundredMegabits});
	// Long enough for a window of most of a megabyte, which is most of a second at 8 Mbit/s.
	for (int frame = 0; frame < 40; ++frame) {
		sync.Step();
	}
	ASSERT_LT(sync.Whole(*joiner.world), 900);
	joiner.link->Change(kSlow);
	// What was already on the way at the old speed drains, and the window comes down.
	for (int frame = 0; frame < 120; ++frame) {
		sync.Step();
	}
	int worst = 0;
	for (int frame = 0; frame < 240; ++frame) {
		sync.Step();
		worst = std::max(worst, sync.Age(*joiner.world));
	}
	std::printf("After slowing: worst age %d Frames, %d whole\n", worst, sync.Whole(*joiner.world));
	EXPECT_LT(sync.Whole(*joiner.world), 1200);
	EXPECT_LE(worst, kLimitFrames);
}

TEST(Pacing, AMessageWaitsItsTurnButAKickAndADestructionDoNot) {
	Sync sync{400};
	const auto joiner = sync.Join(kSlow);
	const flecs::world& client = *joiner.world;
	flecs::entity remote;
	sync.server.query_builder<>().with<networking::Client>().without<networking::LocalClient>().build().each(
		[&](const flecs::entity e) { remote = e; }
	);
	// Until the sync is under way.
	for (int frame = 0; frame < 10; ++frame) {
		sync.Step();
	}
	networking::SendToClient(remote, Note{1});
	// Destroyed while its Spawn still waits: the Client never has it.
	const engine::networking::NetworkId last = sync.cargo.back().get<networking::NetworkIdentity>().id;
	sync.cargo.back().destruct();
	sync.cargo.pop_back();
	bool sawDestroyed = false;
	int frames = 0;
	int heardAt = 0;
	while (heardAt == 0 && frames < 3000) {
		sync.Step();
		++frames;
		client.each([&](const networking::NetworkIdentity& identity) { sawDestroyed |= identity.id == last; });
		heardAt = client.get<Heard>().notes > 0 ? frames : 0;
	}
	std::printf("A Message behind a 4 MB sync at 8 Mbit/s: %d Frames\n", heardAt);
	// Behind all of the sync: about 4 s.
	EXPECT_GT(heardAt, 200);
	EXPECT_EQ(sync.Whole(client), 399);
	EXPECT_FALSE(sawDestroyed);

	// A goodbye goes past everything that waits.
	for (const flecs::entity cargo : sync.cargo) {
		cargo.set<Cargo>({std::string(kCargoBytes, 'd')});
	}
	for (int frame = 0; frame < 30; ++frame) {
		sync.Step();
	}
	networking::Kick(remote, "enough");
	int kicked = 0;
	while (client.get<networking::NetworkStatus>().failure != networking::NetworkFailure::Kicked && kicked < 600) {
		sync.Step();
		++kicked;
	}
	std::printf("A kick during 4 MB of changes: %d Frames\n", kicked);
	EXPECT_LE(kicked, kLimitFrames);
}

TEST(Pacing, ALargeWorldOnALossyLinkIsNotSentEverythingEverySend) {
	Sync sync{0};
	for (int i = 0; i < 4000; ++i) {
		sync.Spawn().set<engine::spatial::Transform>(
			{.position = {static_cast<float>(i), 0.0F, 0.0F}, .scale = glm::vec3{1.0F}}
		);
	}
	networking::ConditionerSettings lossy = kSlow;
	lossy.lossPercent = 5.0F;
	const auto joiner = sync.Join(lossy);
	const auto run = [&sync](const int frames) {
		for (int frame = 0; frame < frames; ++frame) {
			sync.Step();
		}
	};
	run(60);
	// Nothing unreliable arrives for 2 s, more than the sends a Server remembers, so it must start again.
	networking::ConditionerSettings dead = kSlow;
	dead.lossPercent = 100.0F;
	joiner.link->Change(dead);
	run(90);
	joiner.link->Change(lossy);
	run(300);

	int worst = 0;
	for (int frame = 0; frame < 180; ++frame) {
		sync.Step();
		worst = std::max(worst, sync.Age(*joiner.world));
	}
	std::printf("4000 entities, 5%% loss, after a stall: worst age %d Frames\n", worst);
	// All 4000 in every send is 140 KB, 30 times a second, four times what the link carries.
	EXPECT_LE(worst, kLimitFrames);
}

// A send carries only so many bytes of entities the Client hasn't confirmed, and where no send is confirmed in time
// every entity is one. Each must still have its turn.
int OldestOfAll(const networking::ConditionerSettings& settings) {
	constexpr int kEntities = 1000;
	Sync sync{0};
	std::vector<flecs::entity> all;
	for (int i = 0; i < kEntities; ++i) {
		all.push_back(sync.Spawn().set<Beat>({}));
	}
	const auto joiner = sync.Join(settings);
	const auto step = [&] {
		const int next = sync.frame + 1;
		for (const flecs::entity entity : all) {
			entity.set<Beat>({next});
			entity.set<engine::spatial::Transform>(
				{.position = {static_cast<float>(next), 1.0F, 2.0F}, .scale = glm::vec3{1.0F}}
			);
		}
		sync.Step();
	};
	for (int frame = 0; frame < 300; ++frame) {
		step();
	}
	int worst = 0;
	for (int frame = 0; frame < 300; ++frame) {
		step();
		int shown = 0;
		joiner.world->each([&](const Beat& beat) {
			++shown;
			worst = std::max(worst, sync.frame - beat.frame);
		});
		EXPECT_EQ(shown, kEntities + 1);
	}
	return worst;
}

TEST(Pacing, ARoundTripLongerThanTheSendsRememberedStillUpdatesEveryEntity) {
	// 1.2 s, and the Server remembers 32 sends of a thirtieth of a second.
	const int worst = OldestOfAll({.lag = 600ms});
	std::printf("1000 moving entities, 1.2 s round trip: oldest %d Frames\n", worst);
	// 36 Frames on the way, and a turn every few sends.
	EXPECT_LE(worst, 60);
}

TEST(Pacing, ALossyLinkStillUpdatesEveryEntityOfALargeMovingWorld) {
	const int worst = OldestOfAll({.lag = 40ms, .lossPercent = 20.0F});
	std::printf("1000 moving entities, 20%% loss: oldest %d Frames\n", worst);
	EXPECT_LE(worst, 60);
}

// A Client that says it has received more than it was sent.
class Liar final : public networking::ITransport {
public:
	explicit Liar(std::unique_ptr<networking::ITransport> inner) : inner_(std::move(inner)) {}
	std::expected<networking::ConnectionId, std::string> Connect(const std::string_view address) override {
		return inner_->Connect(address);
	}
	void Send(
		const networking::ConnectionId connection,
		const networking::Lane lane,
		const std::span<const std::byte> payload
	) override {
		std::vector<std::byte> message{payload.begin(), payload.end()};
		// A Client's only unreliable Message is its report, which ends with the count, low byte first.
		if (lying && lane == networking::Lane::Unreliable && message.size() >= 4) {
			message[message.size() - 2] = std::byte{0x40}; // about 4 MB more than it had
		}
		inner_->Send(connection, lane, message);
	}
	void Disconnect(const networking::ConnectionId connection, const std::string_view reason) override {
		inner_->Disconnect(connection, reason);
	}
	std::size_t LargestMessage(const networking::ConnectionId connection, const networking::Lane lane) const override {
		return inner_->LargestMessage(connection, lane);
	}
	std::size_t Unacknowledged(const networking::ConnectionId connection) const override {
		return inner_->Unacknowledged(connection);
	}
	std::optional<std::string> RemoteAddress(const networking::ConnectionId connection) const override {
		return inner_->RemoteAddress(connection);
	}
	std::vector<networking::TransportEvent> Poll() override { return inner_->Poll(); }

	bool lying{false};

private:
	std::unique_ptr<networking::ITransport> inner_;
};

TEST(Pacing, AReportOfMoreThanWasSentEndsTheSession) {
	Sync sync{4};
	const auto liar = std::make_shared<Liar>(sync.listener->MakeConnectingEnd());
	flecs::world& client = sync.worlds.AddWorld();
	networking::Join(client, {liar});
	ASSERT_TRUE(sync.worlds.StepUntil([&] {
		return client.get<networking::NetworkStatus>().progress == networking::JoinProgress::Joined;
	}));
	networking::ReportLevelReady(client, client.get<networking::NetworkStatus>().levelNumber);
	ASSERT_TRUE(sync.worlds.StepUntil([&] { return Sync::Whole(client) == 4; }));
	liar->lying = true;
	EXPECT_TRUE(sync.worlds.StepUntil([&] {
		sync.Step();
		return client.get<networking::NetworkStatus>().failure == networking::NetworkFailure::BadMessage;
	}));
}

} // namespace
