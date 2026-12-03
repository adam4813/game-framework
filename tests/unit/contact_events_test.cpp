#include <memory>
#include <set>
#include <string>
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

// A wide static floor (top face at y = 0) with CollisionEvents, and kBoxCount dynamic boxes just above it.
struct PileWorld {
	std::unique_ptr<engine::EngineContext> ctx;

	PileWorld() {
		ctx = std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		std::string level = R"({"entities": [
			{"name": "Floor", "components": {
				"rigid_body": {"motion_type": "static"},
				"collision_shape": {"type": "box", "box_half_extents": [40.0, 0.25, 40.0]},
				"transform": {"position": [0.0, -0.25, 0.0]}
			}})";
		const float half = (kGridSide - 1) * kSpacing * 0.5F;
		for (int x = 0; x < kGridSide; ++x) {
			for (int z = 0; z < kGridSide; ++z) {
				level += R"(, {"name": "Box)"
						 + std::to_string(x * kGridSide + z)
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
		World().lookup("Floor").add<CollisionEvents>();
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

} // namespace
