#include <memory>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::input::InputSample;
using engine::input::InputState;
using engine::input::UICapture;

namespace {

// A headless world whose mouse and keys the test drives, by writing the InputSample the window's poll would fill.
struct CaptureWorld {
	std::unique_ptr<engine::EngineContext> ctx;
	flecs::world& world;
	flecs::entity button;
	int clicks{0};

	CaptureWorld() : ctx(std::make_unique<engine::EngineContext>()), world(*ctx->GetWorld()) {
		button =
			engine::ui::CreateButton(world, {.x = 100.0F, .y = 100.0F, .w = 80.0F, .h = 30.0F}, "Go", [this](auto) {
				++clicks;
			});
	}

	InputSample& Sample() const { return world.get_mut<InputSample>(); }

	// What gameplay (an OnUpdate system after the UI) sees this Frame.
	InputState Frame() {
		InputState seen{};
		const auto probe = world.system("Probe").kind(flecs::OnUpdate).run([&](const flecs::iter& it) {
			seen = it.stage().get<InputState>();
		});
		engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
		probe.destruct();
		return seen;
	}

	void OverButton() { Sample().position = {120.0F, 110.0F}; }
	void Away() { Sample().position = {500.0F, 400.0F}; }
};

TEST(UIPointerCapture, HoveringAButtonSetsPointerCapture) {
	CaptureWorld w;
	w.OverButton();
	w.Frame();

	EXPECT_TRUE(w.world.get<UICapture>().pointer);
	w.Away();
	w.Frame();
	EXPECT_FALSE(w.world.get<UICapture>().pointer);
}

TEST(UIPointerCapture, ClickingAButtonClicksItWithoutGameplaySeeingThePress) {
	CaptureWorld w;
	w.OverButton();
	w.Frame(); // the hover registers; capture takes effect next Frame

	w.Sample().left_down = true;
	const auto press = w.Frame();
	EXPECT_FALSE(press.mouse.left.pressed);
	EXPECT_FALSE(press.mouse.left.state);
	EXPECT_EQ(press.mouse.window_position.x, 120.0F) << "position still flows";

	w.Sample().left_down = false;
	w.Frame();
	EXPECT_EQ(w.clicks, 1);
}

TEST(UIPointerCapture, HoverZeroesScrollForGameplay) {
	CaptureWorld w;
	w.OverButton();
	w.Frame();

	w.Sample().wheel = {0.0F, 3.0F};
	EXPECT_EQ(w.Frame().mouse.scroll.y, 0.0F);
}

TEST(UIPointerCapture, ClickAwayFromUiReachesGameplay) {
	CaptureWorld w;
	w.Away();
	w.Frame();

	w.Sample().left_down = true;
	const auto press = w.Frame();
	EXPECT_TRUE(press.mouse.left.pressed);
	EXPECT_EQ(w.clicks, 0);
}

TEST(UIPointerCapture, DragStartedOnUiStaysCapturedUntilRelease) {
	CaptureWorld w;
	w.OverButton();
	w.Frame();
	w.Sample().left_down = true;
	w.Frame();

	w.Away(); // dragged off the button, still held
	const auto drag = w.Frame();
	EXPECT_FALSE(drag.mouse.left.state);

	w.Sample().left_down = false;
	w.Frame();
	w.Sample().left_down = true;
	const auto next_press = w.Frame();
	EXPECT_TRUE(next_press.mouse.left.pressed) << "a fresh press off the UI is gameplay's";
}

TEST(UIPointerCapture, GameDragOntoAButtonIsNotStolen) {
	CaptureWorld w;
	w.Away();
	w.Frame();
	w.Sample().left_down = true;
	w.Frame();

	w.OverButton();
	w.Frame();
	const auto over = w.Frame();
	EXPECT_TRUE(over.mouse.left.state) << "the drag began on gameplay and stays there";
	EXPECT_EQ(w.clicks, 0) << "and the button doesn't see a press it didn't start";
}

TEST(UIPointerCapture, OpenModalCapturesThePointerAnywhere) {
	CaptureWorld w;
	const auto modal = engine::ui::CreateModal(w.world, {.x = 300.0F, .y = 200.0F, .w = 200.0F, .h = 100.0F});
	w.Away();
	w.Frame();
	EXPECT_TRUE(w.world.get<UICapture>().pointer);

	modal.get_mut<engine::ui::Modal>().open = false;
	w.Frame();
	EXPECT_FALSE(w.world.get<UICapture>().pointer);
}

TEST(UIPointerCapture, LockedCursorSkipsTheGate) {
	CaptureWorld w;
	w.OverButton();
	w.Frame();
	w.Sample().cursor_locked = true;
	w.Sample().left_down = true;

	EXPECT_TRUE(w.Frame().mouse.left.pressed);
}

TEST(UIPointerCapture, KeyboardCaptureWithholdsKeysFromGameplay) {
	CaptureWorld w;
	w.Sample().keys_down.set(engine::input::KeyCode::D);
	w.world.set<UICapture>({.pointer = false, .keyboard = true});

	EXPECT_FALSE(w.Frame().IsKeyDown(engine::input::KeyCode::D));

	w.world.set<UICapture>({});
	EXPECT_TRUE(w.Frame().IsKeyDown(engine::input::KeyCode::D));
}

} // namespace
