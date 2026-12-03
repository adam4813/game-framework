#include <cmath>
#include <memory>
#include <string_view>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

namespace {

using engine::render::CameraFollow;
using engine::render::FollowPosition;
using engine::render::FollowTarget;
using engine::spatial::Transform;
using engine::spatial::WorldTransform;

constexpr float kStep = 1.0F / 60.0F;

struct FollowWorld {
	std::unique_ptr<engine::EngineContext> ctx =
		std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	// A target at `target_pos` and a root camera at the origin that follows it.
	flecs::entity MakeCamera(const CameraFollow& follow, const glm::vec3& target_pos = {0.0F, 0.0F, 0.0F}) const {
		const flecs::entity target = World().entity("Target").set<Transform>({.position = target_pos});
		return World().entity("Cam").set<Transform>({}).set<CameraFollow>(follow).add<FollowTarget>(target);
	}

	void Step(const int frames, const float dt = kStep) const {
		for (int i = 0; i < frames; ++i) {
			engine::fixed_step::RunFrame(World(), dt);
		}
	}
};

TEST(CameraFollow, ZeroSmoothingPutsTheCameraExactlyAtTheTargetPlusOffset) {
	const FollowWorld w;
	const flecs::entity cam = w.MakeCamera({.offset = {0.0F, 5.0F, 8.0F}}, {3.0F, 1.0F, -2.0F});
	w.Step(1);
	const glm::vec3 pos = cam.get<Transform>().position;
	EXPECT_FLOAT_EQ(pos.x, 3.0F);
	EXPECT_FLOAT_EQ(pos.y, 6.0F);
	EXPECT_FLOAT_EQ(pos.z, 6.0F);
}

TEST(CameraFollow, TheCameraSeesTheTargetsPositionFromTheSameFrame) {
	const FollowWorld w;
	const flecs::entity cam = w.MakeCamera({.offset = {0.0F, 0.0F, 10.0F}});
	const flecs::entity target = w.World().lookup("Target");
	// A gameplay system moves the target every frame in OnUpdate, before the camera follows.
	w.World()
		.system<Transform>("MoveTarget")
		.kind(flecs::OnUpdate)
		.each([target](const flecs::entity e, Transform& t) {
			if (e == target) t.position.x += 1.0F;
		})
		.add<engine::scene::GameScene>();
	for (int frame = 1; frame <= 5; ++frame) {
		w.Step(1);
		EXPECT_FLOAT_EQ(cam.get<Transform>().position.x, static_cast<float>(frame)) << "frame " << frame;
		EXPECT_FLOAT_EQ(cam.get<WorldTransform>().position.x, static_cast<float>(frame)) << "frame " << frame;
	}
}

TEST(CameraFollow, ACameraWithoutATargetStaysStill) {
	const FollowWorld w;
	const flecs::entity cam = w.World()
								  .entity("Cam")
								  .set<Transform>({.position = {1.0F, 2.0F, 3.0F}})
								  .set<CameraFollow>({.offset = {9.0F, 9.0F, 9.0F}});
	w.Step(3);
	EXPECT_EQ(cam.get<Transform>().position, glm::vec3(1.0F, 2.0F, 3.0F));
}

TEST(CameraFollow, ATargetThatIsDestroyedLeavesTheCameraWhereItWas) {
	const FollowWorld w;
	const flecs::entity cam = w.MakeCamera({.offset = {0.0F, 0.0F, 4.0F}}, {2.0F, 0.0F, 0.0F});
	w.Step(1);
	w.World().lookup("Target").destruct();
	w.Step(3);
	EXPECT_EQ(cam.get<Transform>().position, glm::vec3(2.0F, 0.0F, 4.0F));
}

TEST(CameraFollow, SmoothingConvergesInTheSameTimeAtDifferentFrameRates) {
	// Time constant 0.25 s: after 1 s the camera has closed 1 - exp(-4) = 98.17% of a 10 unit gap.
	const float expected = 10.0F * (1.0F - std::exp(-4.0F));
	for (const int fps : {30, 60, 144}) {
		const FollowWorld w;
		const flecs::entity cam = w.MakeCamera({.smoothing = 0.25F}, {10.0F, 0.0F, 0.0F});
		// The camera starts at the origin; the first Step also seeds nothing, so run exactly one second.
		w.Step(fps, 1.0F / static_cast<float>(fps));
		EXPECT_NEAR(cam.get<Transform>().position.x, expected, 1e-3F) << fps << " fps";
	}
}

TEST(CameraFollow, BoundsClampTheCameraPosition) {
	const FollowWorld w;
	const flecs::entity cam = w.MakeCamera(
		{.offset = {0.0F, 0.0F, 5.0F},
		 .use_bounds = true,
		 .bounds_min = {-2.0F, -1.0F, -10.0F},
		 .bounds_max = {2.0F, 1.0F, 10.0F}},
		{50.0F, -30.0F, 0.0F}
	);
	w.Step(1);
	EXPECT_EQ(cam.get<Transform>().position, glm::vec3(2.0F, -1.0F, 5.0F));
}

TEST(CameraFollow, SmoothingStaysInsideTheBoundsToo) {
	const CameraFollow
		follow{.smoothing = 0.1F, .use_bounds = true, .bounds_min = glm::vec3(-1.0F), .bounds_max = glm::vec3(1.0F)};
	const glm::vec3 next = FollowPosition(follow, {0.9F, 0.0F, 0.0F}, {100.0F, 0.0F, 0.0F}, 10.0F);
	EXPECT_FLOAT_EQ(next.x, 1.0F);
}

TEST(CameraFollow, LevelJsonAuthorsTheFollowCameraAndItsTarget) {
	const FollowWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Hero", "components": {"transform": {"position": [4.0, 0.0, 0.0]}}},
		{"name": "Cam", "components": {
			"transform": {},
			"camera_follow": {"offset": [0.0, 3.0, 6.0], "smoothing": 0.5,
				"bounds": {"min": [-1.0, 0.0, 0.0], "max": [1.0, 9.0, 9.0]}}
		}, "refs": {"follow_target": "Hero"}}
	]})");
	const flecs::entity cam = w.World().lookup("Cam");
	const auto& follow = cam.get<CameraFollow>();
	EXPECT_EQ(follow.offset, glm::vec3(0.0F, 3.0F, 6.0F));
	EXPECT_FLOAT_EQ(follow.smoothing, 0.5F);
	EXPECT_TRUE(follow.use_bounds);
	EXPECT_EQ(follow.bounds_max, glm::vec3(1.0F, 9.0F, 9.0F));
	EXPECT_EQ(cam.target<FollowTarget>(), w.World().lookup("Hero"));
}

TEST(CameraFollow, TheFollowSystemIsPausableLikeOtherGameplayTimeSystems) {
	const FollowWorld w;
	bool found = false;
	bool pausable = false;
	w.World().query_builder<>().with(flecs::System).build().each([&](const flecs::entity e) {
		if (std::string_view{e.name().c_str()} == "CameraFollowUpdate") {
			found = true;
			pausable = e.has<engine::ecs::Pausable>();
		}
	});
	ASSERT_TRUE(found);
	EXPECT_TRUE(pausable);
}

} // namespace
