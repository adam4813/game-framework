// How a Remote Client shows what moves, in whole worlds over a poor link: smoothly, a little in the past. It uses the
// public test library, and compares only what the worlds show.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <gtest/gtest.h>

#include "engine_testing/networking/network_test_worlds.hpp"
#include "scoped_default_logger.hpp"

using engine_testing::NetworkTestSettings;
using engine_testing::NetworkTestWorlds;
namespace networking = engine::networking;
namespace spatial = engine::spatial;
namespace physics = engine::physics;
using networking::NetworkIdentity;
using networking::Replicated;

namespace {

using namespace std::chrono_literals;

// Metres a Frame: 3 a second.
constexpr float kStep = 0.05F;
// "Smooth": no Frame shows a step of more than this. The clock runs at most 5% fast, so it is not much over kStep.
constexpr float kMostStep = kStep * 1.2F;

// Where the Client's Tick systems saw the prop.
struct OnTick {
	glm::vec3 position{0.0F};
};

void Game(engine::EngineContext& context) {
	flecs::world& world = *context.GetWorld();
	context.GetModuleRegistry().Import(world, "physics");
	world.prefab("Crate").set<spatial::Transform>({}).add<Replicated>();
	world.prefab("Lamp")
		.add<Replicated>()
		.set<spatial::Transform>({})
		.set<physics::CollisionShape>({.type = physics::ShapeType::Sphere, .sphere_radius = 0.2F})
		.set<physics::RigidBody>({.motion_type = physics::MotionType::Kinematic});
}

class Interpolation : public testing::Test {
protected:
	Interpolation() : worlds_{Game, NetworkTestSettings{.network = {.lag = 60ms, .jitter = 35ms, .lossPercent = 1}}} {}

	flecs::entity Spawn(const char* prefab, const glm::vec3& position) {
		return worlds_.Server()
			.entity()
			.is_a(worlds_.Server().lookup(prefab))
			.set<spatial::Transform>({.position = position, .scale = glm::vec3{1.0F}});
	}

	// Joins, and gives the Client's entity for `theirs` once it has come to rest there.
	flecs::entity Join(const flecs::entity theirs) {
		worlds_.Host();
		client_ = &worlds_.AddRemoteClient();
		flecs::entity ours;
		EXPECT_TRUE(worlds_.StepUntil([&] {
			return client_->get<networking::NetworkStatus>().progress == networking::JoinProgress::Joined;
		}));
		networking::ReportLevelReady(*client_, client_->get<networking::NetworkStatus>().levelNumber);
		EXPECT_TRUE(worlds_.StepUntil([&] {
			client_->each([&](const flecs::entity e, const NetworkIdentity& identity) {
				const auto* wanted = theirs.try_get<NetworkIdentity>();
				if (wanted != nullptr && identity.id == wanted->id) {
					ours = e;
				}
			});
			return static_cast<bool>(ours);
		}));
		worlds_.Step(30);
		return ours;
	}

	static void MoveTo(const flecs::entity entity, const glm::vec3& position) {
		auto transform = entity.get<spatial::Transform>();
		transform.position = position;
		entity.set<spatial::Transform>(transform);
	}

	static glm::vec3 At(const flecs::entity entity) { return entity.get<spatial::WorldTransform>().position; }

	test_support::ScopedDefaultLogger logger_;
	NetworkTestWorlds worlds_;
	flecs::world* client_{nullptr};
};

TEST_F(Interpolation, ASteadilyMovingEntityNeverGoesBackOrJumps) {
	const flecs::entity prop = Spawn("Lamp", {0.0F, 1.0F, 0.0F});
	const flecs::entity ours = Join(prop);
	client_->component<OnTick>();
	client_->set<OnTick>({});
	client_->system("ReadOnTick")
		.kind(flecs::PostUpdate)
		.run([ours](flecs::iter& it) {
			it.stage().get_mut<OnTick>().position = ours.get<spatial::WorldTransform>().position;
			while (it.next()) {}
		})
		.add<engine::ecs::FixedStep>();

	float x = 0.0F;
	float shown = At(ours).x;
	for (int frame = 0; frame < 900; ++frame) {
		x += kStep;
		MoveTo(prop, {x, 1.0F, 0.0F});
		worlds_.Step();
		const float now = At(ours).x;
		ASSERT_GE(now, shown) << "frame " << frame;
		ASSERT_LE(now - shown, kMostStep) << "frame " << frame;
		shown = now;
		if (frame > 60) {
			// Behind by the link and the delay, and no further.
			ASSERT_GT(x - now, 0.2F) << "frame " << frame;
			ASSERT_LT(x - now, 0.8F) << "frame " << frame;
			// The drawing pose and the Tick's are one function of time, read here at the same time.
			const double tick = client_->get<networking::PlaybackClock>().tick;
			const auto pose = networking::InterpolatedPose(ours, tick);
			ASSERT_TRUE(pose);
			ASSERT_NEAR(pose->position.x, now, 1e-4F) << "frame " << frame;
			ASSERT_NEAR(client_->get<OnTick>().position.x, now, 1e-3F) << "frame " << frame;
		}
	}
	// Taken out of Interpolation it shows what arrives, and handed back it is blended into the past again.
	// Units behind the Server, over the last half of each second.
	std::vector<float> behind;
	for (const bool taken : {true, false}) {
		if (taken) {
			ours.add<networking::NoInterpolation>();
		}
		else {
			ours.remove<networking::NoInterpolation>();
		}
		float total = 0.0F;
		for (int frame = 0; frame < 60; ++frame) {
			x += kStep;
			MoveTo(prop, {x, 1.0F, 0.0F});
			worlds_.Step();
			if (!taken) {
				ASSERT_LE(std::abs(At(ours).x - shown), kStep * 3.0F) << "frame " << frame;
			}
			shown = At(ours).x;
			total += frame < 30 ? 0.0F : x - shown;
		}
		behind.push_back(total / 30.0F);
	}
	EXPECT_GT(behind[1] - behind[0], 0.15F) << behind[0] << " then " << behind[1];
	EXPECT_FALSE(worlds_.Server().has<networking::PlaybackClock>());
	EXPECT_FALSE(networking::InterpolatedPose(prop, 100.0));
}

TEST_F(Interpolation, AMissingUpdateIsBridgedUpToTheLimitAndThenBlendedBack) {
	const flecs::entity prop = Spawn("Crate", {0.0F, 1.0F, 0.0F});
	const flecs::entity ours = Join(prop);
	float x = 0.0F;
	const auto run = [&](const int frames) {
		for (int frame = 0; frame < frames; ++frame) {
			x += kStep;
			MoveTo(prop, {x, 1.0F, 0.0F});
			worlds_.Step();
		}
	};
	// A Server that stalls runs no Tick, so nothing more of it arrives.
	auto& config = worlds_.Server().get_mut<engine::fixed_step::FixedStepConfig>();
	const int ticks = config.max_catch_up_ticks;

	// A short gap is carried over, and the move back from it, as the prop stopped meanwhile, is a blend.
	run(120);
	config.max_catch_up_ticks = 0;
	worlds_.Step(27);
	float shown = At(ours).x;
	EXPECT_GT(shown, x);
	config.max_catch_up_ticks = ticks;
	for (int frame = 0; frame < 90; ++frame) {
		worlds_.Step();
		ASSERT_LE(std::abs(At(ours).x - shown), 0.2F) << "frame " << frame;
		shown = At(ours).x;
	}
	EXPECT_NEAR(shown, x, 1e-3F);

	// A long one is carried for a quarter of a second past the newest state, and held there.
	worlds_.Step(1200);
	run(120);
	config.max_catch_up_ticks = 0;
	worlds_.Step(60);
	const float held = At(ours).x;
	EXPECT_GT(held, x + 0.4F);
	EXPECT_LT(held, x + 0.8F);
	worlds_.Step(30);
	EXPECT_FLOAT_EQ(At(ours).x, held);
	config.max_catch_up_ticks = ticks;
	worlds_.Step(120);
	EXPECT_NEAR(At(ours).x, x, 1e-3F);
}

TEST_F(Interpolation, AfterARestItStartsWhereItWasAndATeleportIsAJump) {
	const flecs::entity prop = Spawn("Crate", {0.0F, 1.0F, 0.0F});
	const flecs::entity ours = Join(prop);
	worlds_.Step(240);

	float x = 0.0F;
	float shown = 0.0F;
	for (int frame = 0; frame < 120; ++frame) {
		x += kStep;
		MoveTo(prop, {x, 1.0F, 0.0F});
		worlds_.Step();
		ASSERT_GE(At(ours).x, shown) << "frame " << frame;
		ASSERT_LE(At(ours).x - shown, kMostStep) << "frame " << frame;
		shown = At(ours).x;
	}
	EXPECT_GT(shown, 4.0F);
	worlds_.Step(120);
	ASSERT_NEAR(At(ours).x, x, 1e-3F);

	// Far, which the speed limit catches, and near, which only the Server's word does.
	for (const float jump : {500.0F, 1.5F}) {
		const float from = x;
		x += jump;
		MoveTo(prop, {x, 1.0F, 0.0F});
		if (jump < 2.0F) {
			networking::MarkTeleport(prop);
		}
		for (int frame = 0; frame < 120; ++frame) {
			worlds_.Step();
			const float now = At(ours).x;
			ASSERT_TRUE(std::abs(now - from) < 1e-3F || std::abs(now - x) < 1e-3F) << jump << " shows " << now;
		}
		EXPECT_NEAR(At(ours).x, x, 1e-3F);
	}
}

TEST_F(Interpolation, AChangeOfParentWhileMovingShowsNoJump) {
	const flecs::entity carrier = Spawn("Crate", {0.0F, 0.0F, 0.0F});
	const flecs::entity prop = Spawn("Lamp", {0.0F, 1.0F, 0.0F});
	const flecs::entity ours = Join(prop);

	glm::vec3 shown = At(ours);
	float x = 0.0F;
	int carried = 0;
	for (int frame = 0; frame < 600; ++frame) {
		x += kStep;
		MoveTo(carrier, {x, 0.0F, 0.0F});
		// Picked up and put down where it is, so the Server's path is straight.
		const bool holding = (frame / 45) % 2 == 1;
		if (holding && prop.parent() != carrier) {
			prop.child_of(carrier);
		}
		else if (!holding && prop.parent() == carrier) {
			prop.remove(flecs::ChildOf, flecs::Wildcard);
		}
		MoveTo(prop, {holding ? 0.0F : x, 1.0F, 0.0F});
		worlds_.Step();
		ASSERT_LE(glm::distance(At(ours), shown), kMostStep * 1.5F) << "frame " << frame << " at " << At(ours).x;
		ASSERT_GE(At(ours).x, shown.x - 1e-3F) << "frame " << frame;
		ASSERT_NEAR(At(ours).y, 1.0F, 1e-3F) << "frame " << frame;
		shown = At(ours);
		carried += ours.parent() ? 1 : 0;
	}
	EXPECT_GT(carried, 200);
}

} // namespace
