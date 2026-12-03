#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::physics::CollisionEvents;
using engine::physics::CollisionInfo;
using engine::spatial::WorldTransform;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
// A grid of kGridSide x kGridSide unit boxes, all at the same height, so they reach the floor on the same Tick and
// Jolt's job threads report their contacts at once.
constexpr int kGridSide = 20;
constexpr int kBoxCount = kGridSide * kGridSide;
constexpr float kSpacing = 1.5F;
constexpr float kDropHeight = 1.0F;
// Long enough for every box to land and settle.
constexpr int kSettleFrames = 120;

// A wide static floor (top face at y = 0) and a grid_side x grid_side grid of dynamic unit boxes just above it. The
// floor gets CollisionEvents when `floor_events` is set.
struct PileWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	explicit PileWorld(const int grid_side = kGridSide, const bool floor_events = true) {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		std::string level = R"({"entities": [
			{"name": "Floor", "components": {
				"rigid_body": {"motion_type": "static"},
				"collision_shape": {"type": "box", "box_half_extents": [40.0, 0.25, 40.0]},
				"transform": {"position": [0.0, -0.25, 0.0]}
			}})";
		const float half = (grid_side - 1) * kSpacing * 0.5F;
		for (int x = 0; x < grid_side; ++x) {
			for (int z = 0; z < grid_side; ++z) {
				level += R"(, {"name": "Box)"
						 + std::to_string(x * grid_side + z)
						 + R"(", "components": {
					"rigid_body": {"motion_type": "dynamic"},
					"collision_shape": {"type": "box", "box_half_extents": [0.5, 0.5, 0.5]},
					"transform": {"position": [)"
						 + std::to_string(x * kSpacing - half)
						 + ", "
						 + std::to_string(kDropHeight)
						 + ", "
						 + std::to_string(z * kSpacing - half)
						 + "]}}}";
			}
		}
		level += "]}";
		engine::level::LoadLevelFromSource(World(), level);
		if (floor_events) {
			World().lookup("Floor").add<CollisionEvents>();
		}
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
};

// Bodies that start touching on the same Tick report their contacts from several Jolt job threads at once. The events
// must all arrive intact (no lost or corrupted events, no crash), each box's landing must reach the floor's
// CollisionEvents, and each Frame's events come sorted by entity pair whatever the thread timing.
TEST(ContactEvents, ManyBodiesLandingTogetherReportEveryContactInPairOrder) {
	const PileWorld w;
	const flecs::entity floor = w.World().lookup("Floor");

	std::set<flecs::entity_t> landed;
	for (int frame = 0; frame < kSettleFrames; ++frame) {
		engine::fixed_step::RunFrame(w.World(), kTickDt);

		const auto& events = floor.get<CollisionEvents>().events;
		for (size_t i = 0; i < events.size(); ++i) {
			const CollisionInfo& event = events[i];
			EXPECT_FALSE(event.contacts.empty());
			landed.insert(event.entity_a == floor.id() ? event.entity_b : event.entity_a);
			if (i > 0) {
				const CollisionInfo& prev = events[i - 1];
				EXPECT_LE(std::pair(prev.entity_a, prev.entity_b), std::pair(event.entity_a, event.entity_b))
					<< "frame "
					<< frame
					<< ", event "
					<< i;
			}
		}
	}

	EXPECT_EQ(landed.size(), static_cast<size_t>(kBoxCount));
	for (int i = 0; i < kBoxCount; ++i) {
		const std::string name = "Box" + std::to_string(i);
		EXPECT_NEAR(w.World().lookup(name.c_str()).get<WorldTransform>().position.y, 0.5F, 0.05F) << name;
	}
}

// A system that adds CollisionEvents earlier in a Frame, declaring write<CollisionEvents>(), gets that Frame's events.
TEST(ContactEvents, CollisionEventsAddedEarlierInTheFrameReceiveThatFramesEvents) {
	// The Frame the lone box lands in, from a world that listens from the start.
	int landing_frame = -1;
	{
		const PileWorld reference(1);
		const flecs::entity floor = reference.World().lookup("Floor");
		for (int frame = 0; frame < kSettleFrames && landing_frame < 0; ++frame) {
			engine::fixed_step::RunFrame(reference.World(), kTickDt);
			if (!floor.get<CollisionEvents>().events.empty()) landing_frame = frame;
		}
	}
	ASSERT_GE(landing_frame, 0);

	const PileWorld w(1, false);
	const flecs::entity floor = w.World().lookup("Floor");
	int frame = 0;
	std::ignore = w.World()
					  .system("ListenOnLandingFrame")
					  .kind(flecs::OnUpdate)
					  .write<CollisionEvents>()
					  .run([floor, &frame, landing_frame](flecs::iter& it) {
						  while (it.next()) {}
						  if (frame == landing_frame) floor.add<CollisionEvents>();
					  });
	for (; frame <= landing_frame; ++frame) {
		engine::fixed_step::RunFrame(w.World(), kTickDt);
	}

	ASSERT_TRUE(floor.has<CollisionEvents>());
	EXPECT_EQ(floor.get<CollisionEvents>().events.size(), 1U);
}

} // namespace
