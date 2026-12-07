#include <memory>

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::scene::SceneBase;
using test_support::EngineWorld;

namespace {

struct MenuSceneTag {};
struct PlaySceneTag {};

// A menu whose Play button switches to the play scene. Unload destroys the button, so unless the switch is deferred
// it destroys the button (and the OnClick still running) in the middle of the callback. The callback records whether
// its button outlived the switch call.
class MenuScene : public SceneBase {
public:
	explicit MenuScene(bool& buttonAliveAfterSwitch) : buttonAliveAfterSwitch_(buttonAliveAfterSwitch) {}

	void Load(flecs::world& world) override {
		const auto root = world.entity("MenuUI");
		world.entity()
			.child_of(root)
			.set_name("PlayButton")
			.set<engine::ui::OnClick>({[this](const flecs::entity button) {
				engine::scene::ActivateScene<PlaySceneTag>(button.world());
				buttonAliveAfterSwitch_ = button.is_alive();
			}});
	}
	void Unload(flecs::world& world) override { world.lookup("MenuUI").destruct(); }

private:
	bool& buttonAliveAfterSwitch_;
};

TEST(EngineWorld, AClickThatSwitchesSceneLandsAfterTheCallback) {
	bool buttonAliveAfterSwitch = false;
	const EngineWorld game(".", [&buttonAliveAfterSwitch](engine::EngineContext& ctx) {
		engine::scene::RegisterScene<MenuSceneTag>(
			*ctx.GetWorld(),
			std::make_shared<MenuScene>(buttonAliveAfterSwitch)
		);
		engine::scene::RegisterScene<PlaySceneTag>(*ctx.GetWorld(), std::make_shared<SceneBase>());
	});
	engine::scene::ActivateScene<MenuSceneTag>(game.World());

	game.Click("MenuUI::PlayButton");

	EXPECT_TRUE(buttonAliveAfterSwitch);
	EXPECT_TRUE(game.IsActive<PlaySceneTag>());
	EXPECT_FALSE(game.IsActive<MenuSceneTag>());
	EXPECT_FALSE(game.World().lookup("MenuUI").is_valid());
}

TEST(EngineWorld, RunUntilStopsOnTheFrameItsConditionHolds) {
	EngineWorld game;
	int frames = 0;
	game.World().system("CountFrames").kind(flecs::OnUpdate).run([&frames](flecs::iter&) { ++frames; });

	EXPECT_TRUE(game.RunUntil([&frames] { return frames == 3; }));

	EXPECT_EQ(frames, 3);
}

TEST(EngineWorld, StepSecondsRunsSixtyFramesASecond) {
	EngineWorld game;
	int frames = 0;
	game.World().system("CountFrames").kind(flecs::OnUpdate).run([&frames](flecs::iter&) { ++frames; });

	game.StepSeconds(0.5F);

	EXPECT_EQ(frames, 30);
}

TEST(EngineWorld, RunUntilAtItsFrameLimitFailsNamingTheLimit) {
	EngineWorld game;
	bool done = true;

	EXPECT_NONFATAL_FAILURE(done = game.RunUntil([] { return false; }, 7), "not done after 7 frames");

	EXPECT_FALSE(done);
}

TEST(EngineWorld, LookupOfAMissingPathFailsNamingThePath) {
	const EngineWorld game;

	EXPECT_NONFATAL_FAILURE(EXPECT_FALSE(game.Lookup("No::Such::Entity")), "No::Such::Entity");
}

} // namespace
