#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::input::InputSample;
using engine::input::InputState;
namespace KeyCode = engine::input::KeyCode;
using engine::input::UICapture;

namespace {

// A headless world whose mouse, keys and typed text the test drives, by writing the InputSample the window's poll would
// fill.
struct KeyboardWorld {
	std::unique_ptr<engine::EngineContext> ctx;
	flecs::world& world;
	flecs::entity field;
	std::string text;
	int submits{0};

	KeyboardWorld() : ctx(std::make_unique<engine::EngineContext>()), world(*ctx->GetWorld()) {
		field = engine::ui::CreateTextInput(
			world,
			{.x = 100.0F, .y = 100.0F, .w = 200.0F, .h = 30.0F},
			"",
			[this](flecs::entity, const std::string& t) { text = t; }
		);
		field.get_mut<engine::ui::TextInput>().on_submit = [this](flecs::entity, const std::string&) { ++submits; };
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

	// A press Frame then a release Frame at (x, y).
	void Click(const float x, const float y) {
		Sample().position = {x, y};
		Sample().left_down = true;
		Frame();
		Sample().left_down = false;
		Frame();
	}
	void FocusField() { Click(150.0F, 110.0F); }
	void ClickAway() { Click(600.0F, 500.0F); }
};

TEST(UIKeyboardCapture, FocusingATextFieldSetsKeyboardCapture) {
	KeyboardWorld w;
	EXPECT_FALSE(w.world.get<UICapture>().keyboard);
	w.FocusField();
	EXPECT_TRUE(w.world.get<UICapture>().keyboard);
}

TEST(UIKeyboardCapture, TypingWasdIntoAFocusedFieldLeavesGameplayKeysUp) {
	KeyboardWorld w;
	w.FocusField();

	w.Sample().keys_down.set(KeyCode::W);
	w.Sample().text = "w";
	const auto seen = w.Frame();
	EXPECT_FALSE(seen.IsKeyDown(KeyCode::W));
	EXPECT_FALSE(seen.WasKeyPressed(KeyCode::W));
	EXPECT_EQ(w.text, "w") << "the field still gets the typed text";
}

TEST(UIKeyboardCapture, FieldStillGetsBackspaceAndReturn) {
	KeyboardWorld w;
	w.FocusField();
	w.Sample().text = "ab";
	w.Frame();
	w.Sample().text.clear();
	ASSERT_EQ(w.text, "ab");

	w.Sample().keys_down.set(KeyCode::Backspace);
	w.Sample().key_presses.set(KeyCode::Backspace);
	const auto seen = w.Frame();
	EXPECT_FALSE(seen.IsKeyDown(KeyCode::Backspace));
	EXPECT_FALSE(seen.WasKeyPressedOrRepeated(KeyCode::Backspace));
	EXPECT_EQ(w.text, "a");
	w.Sample().keys_down.reset(KeyCode::Backspace);
	w.Sample().key_presses.reset(KeyCode::Backspace);
	w.Frame();

	w.Sample().keys_down.set(KeyCode::Return);
	const auto enter = w.Frame();
	EXPECT_FALSE(enter.IsKeyDown(KeyCode::Return));
	EXPECT_EQ(w.submits, 1);
}

TEST(UIKeyboardCapture, ClickingAwayRestoresGameplayNextFrame) {
	KeyboardWorld w;
	w.FocusField();
	w.ClickAway();
	EXPECT_FALSE(w.world.get<UICapture>().keyboard);

	w.Sample().keys_down.set(KeyCode::W);
	EXPECT_TRUE(w.Frame().IsKeyDown(KeyCode::W));
}

TEST(UIKeyboardCapture, UnfocusedFieldLeavesGameplayKeysAlone) {
	KeyboardWorld w;
	w.Sample().keys_down.set(KeyCode::W);
	EXPECT_TRUE(w.Frame().IsKeyDown(KeyCode::W));
}

TEST(UIKeyboardCapture, DestroyingTheFocusedFieldFreesTheKeyboard) {
	KeyboardWorld w;
	w.FocusField();
	w.field.destruct();
	w.Frame();
	EXPECT_FALSE(w.world.get<UICapture>().keyboard);
}

} // namespace
