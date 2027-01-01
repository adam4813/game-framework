#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine_world.hpp"
#include "game/game.hpp"
#include "game/scene_list.hpp"
#include "game/synth_scene.hpp"
#include "game/title_scene.hpp"

using namespace engine;

namespace {

constexpr int kExtraRows = 20;

// Sandbox on its title scene, with kExtraRows more entries than it ships, so the list overflows. Activating
// "Extra <n>" writes n to `activated`.
struct SceneListWorld : test_support::EngineWorld {
	int activated = -1;

	SceneListWorld() :
			EngineWorld(SANDBOX_TEST_ASSET_DIR, [](EngineContext& context) {
				context.GetWorld()->import<game::GameModule>();
			}) {
		for (int i = 0; i < kExtraRows; ++i) {
			game::AddToSceneList(
				World(),
				{.name = "Extra " + std::to_string(i), .activate = [this, i](const flecs::world&) { activated = i; }}
			);
		}
		// The title scene builds its rows when it loads, so leave it and come back.
		scene::ActivateScene<game::SynthSceneTag>(World());
		scene::ActivateScene<game::TitleSceneTag>(World());
		Step(2);
	}

	void Press(const int key, const int times = 1) {
		for (int i = 0; i < times; ++i) {
			Tap(key);
			Step(2);
		}
	}

	[[nodiscard]] flecs::entity List() const { return Lookup("TitleUI::SceneList"); }
	[[nodiscard]] float Scroll() const { return List().get<ui::ScrollRect>().scroll.y; }
	[[nodiscard]] int Selected() const { return List().get<game::SceneListSelection>().row; }
	[[nodiscard]] int RowCount() const { return static_cast<int>(World().get<game::SceneList>().entries.size()); }

	[[nodiscard]] bool SelectedRowInView() const {
		const auto& entry = World().get<game::SceneList>().entries[Selected()];
		const std::string path = "TitleUI::SceneList::Rows::" + game::SceneListButtonName(entry.name);
		const core::Rect row = Lookup(path.c_str()).get<ui::UIRect>().rect;
		const core::Rect view = List().get<ui::UIRect>().rect;
		const float top = row.y - Scroll();
		return top >= view.y - 0.01F && top + row.h <= view.y + view.h + 0.01F;
	}
};

TEST(SceneList, ShowsARowPerEntryInRegistrationOrder) {
	const SceneListWorld sandbox;
	std::vector<std::string> labels;
	sandbox.Lookup("TitleUI::SceneList::Rows").children([&](const flecs::entity row) {
		labels.push_back(row.get<ui::Button>().label);
	});

	ASSERT_EQ(labels.size(), 8U + kExtraRows);
	EXPECT_EQ(labels.front(), "Play Cube");
	EXPECT_EQ(labels[8], "Extra 0");
	EXPECT_EQ(labels.back(), "Extra 19");
}

TEST(SceneList, KeysMoveTheSelectionKeepItInViewAndStopAtTheEnds) {
	SceneListWorld sandbox;
	EXPECT_EQ(sandbox.Selected(), 0);

	for (int i = 1; i < sandbox.RowCount(); ++i) {
		sandbox.Press(input::KeyCode::Down);
		ASSERT_EQ(sandbox.Selected(), i);
		ASSERT_TRUE(sandbox.SelectedRowInView()) << "row " << i;
	}
	EXPECT_GT(sandbox.Scroll(), 0.0F);
	sandbox.Press(input::KeyCode::Down);
	EXPECT_EQ(sandbox.Selected(), sandbox.RowCount() - 1);

	for (int i = sandbox.RowCount() - 2; i >= 0; --i) {
		sandbox.Press(input::KeyCode::Up);
		ASSERT_EQ(sandbox.Selected(), i);
		ASSERT_TRUE(sandbox.SelectedRowInView()) << "row " << i;
	}
	sandbox.Press(input::KeyCode::Up);
	EXPECT_EQ(sandbox.Selected(), 0);
}

TEST(SceneList, AHeldKeyMovesOnceThenRepeats) {
	SceneListWorld sandbox;

	sandbox.Hold(input::KeyCode::Down);
	sandbox.StepSeconds(0.3F);
	EXPECT_EQ(sandbox.Selected(), 1);

	sandbox.StepSeconds(0.7F);
	EXPECT_GT(sandbox.Selected(), 5);
}

TEST(SceneList, TheMouseWheelScrollsWithoutMovingTheSelection) {
	const SceneListWorld sandbox;
	const core::Rect view = sandbox.List().get<ui::UIRect>().rect;
	auto& mouse = sandbox.World().get_mut<input::RawInput>().mouse;
	mouse.window_position = {.x = view.x + view.w / 2.0F, .y = view.y + view.h / 2.0F};
	mouse.scroll.y = -2.0F;

	// The system alone: a whole Frame would poll the input again, and a headless window has no wheel.
	test_support::RunSystem(sandbox.World(), "UIScrollRectUpdate");

	EXPECT_GT(sandbox.Scroll(), 0.0F);
	EXPECT_EQ(sandbox.Selected(), 0);
}

TEST(SceneList, EnterActivatesTheSelectedRow) {
	SceneListWorld sandbox;

	sandbox.Press(input::KeyCode::Down, 8 + 3);
	sandbox.Press(input::KeyCode::Return);

	EXPECT_EQ(sandbox.activated, 3);
}

TEST(SceneList, AClickRequestActivatesARow) {
	SceneListWorld sandbox;

	sandbox.Lookup("TitleUI::SceneList::Rows::Extra7Button").add<ui::UIClickRequest>();
	sandbox.Step(2);

	EXPECT_EQ(sandbox.activated, 7);
}

TEST(SceneList, KeysDoNothingWhileAModalIsOpen) {
	SceneListWorld sandbox;
	sandbox.Click("TitleUI::SettingsButton");
	sandbox.Step(2);

	sandbox.Press(input::KeyCode::Down);
	sandbox.Press(input::KeyCode::Return);

	EXPECT_EQ(sandbox.Selected(), 0);
	EXPECT_TRUE(sandbox.IsActive<game::TitleSceneTag>());
}

TEST(SceneList, KeysDoNothingWhileATextFieldHasFocus) {
	SceneListWorld sandbox;
	sandbox.World().get_mut<ui::UIFocus>().focused = ui::CreateTextInput(sandbox.World(), {});

	sandbox.Press(input::KeyCode::Down);

	EXPECT_EQ(sandbox.Selected(), 0);
}

TEST(SceneList, ARepeatedNameIsNotListedTwice) {
	const SceneListWorld sandbox;
	const int before = sandbox.RowCount();

	game::AddToSceneList(sandbox.World(), {.name = "Play Cube", .activate = {}});

	EXPECT_EQ(sandbox.RowCount(), before);
}

} // namespace
