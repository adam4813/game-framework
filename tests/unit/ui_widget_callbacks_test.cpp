#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

namespace ui = engine::ui;
namespace KeyCode = engine::input::KeyCode;
using engine::core::Rect;
using engine::input::InputSample;
using test_support::EngineWorld;

namespace {

// Added to a widget by its own callback.
struct Touched {};

constexpr Rect kWidget{.x = 100.0F, .y = 100.0F, .w = 200.0F, .h = 30.0F};
// A second widget of the same kind, away from every click.
constexpr Rect kOther{.x = 100.0F, .y = 400.0F, .w = 200.0F, .h = 30.0F};

// A headless world whose mouse and typed text the test drives, recording the last callback a widget made.
struct WidgetWorld {
	EngineWorld game;
	flecs::entity widget; // the one the last callback was given
	std::string value;
	int calls{0};
	bool landedInCallback{false};

	WidgetWorld() { World().component<Touched>(); }

	[[nodiscard]] flecs::world& World() const { return game.World(); }
	[[nodiscard]] InputSample& Sample() const { return World().get_mut<InputSample>(); }

	// What each callback does: records its arguments and makes a structural change through the widget's world.
	void Record(const flecs::entity called, std::string called_value) {
		widget = called;
		value = std::move(called_value);
		++calls;
		called.world().entity(called).add<Touched>();
		landedInCallback = called.has<Touched>();
	}

	void Click(const float x, const float y) {
		Sample().position = {x, y};
		Sample().left_down = true;
		game.Step();
		Sample().left_down = false;
		game.Step();
	}

	void ExpectCalledFor(const flecs::entity expected, const std::string& expected_value) const {
		EXPECT_EQ(calls, 1);
		EXPECT_EQ(widget, expected);
		EXPECT_EQ(value, expected_value);
		EXPECT_FALSE(landedInCallback) << "the callback's world is the system's stage, so its change waits";
		EXPECT_TRUE(expected.has<Touched>()) << "the change lands once the frame is over";
	}
};

TEST(UIWidgetCallbacks, ASliderPassesItselfAndItsValue) {
	WidgetWorld w;
	const auto record = [&w](const flecs::entity e, const float v) { w.Record(e, std::to_string(v)); };
	const auto slider = ui::CreateSlider(w.World(), kWidget, 0.0F, 0.0F, 1.0F, record);
	ui::CreateSlider(w.World(), kOther, 0.0F, 0.0F, 1.0F, record);
	w.Click(299.0F, 110.0F); // past the end of the track
	w.ExpectCalledFor(slider, std::to_string(1.0F));
}

TEST(UIWidgetCallbacks, ACheckboxPassesItselfAndItsNewState) {
	WidgetWorld w;
	const auto record = [&w](const flecs::entity e, const bool on) { w.Record(e, on ? "on" : "off"); };
	const auto checkbox = ui::CreateCheckbox(w.World(), kWidget, "Mute", false, record);
	ui::CreateCheckbox(w.World(), kOther, "Other", false, record);
	w.Click(110.0F, 110.0F);
	w.ExpectCalledFor(checkbox, "on");
}

TEST(UIWidgetCallbacks, ARadioPassesItselfAndItsValue) {
	WidgetWorld w;
	const auto record = [&w](const flecs::entity e, const std::string& v) { w.Record(e, v); };
	const auto radio = ui::CreateRadio(w.World(), kWidget, "size", "small", "Small", record);
	ui::CreateRadio(w.World(), kOther, "size", "large", "Large", record);
	w.Click(110.0F, 110.0F);
	w.ExpectCalledFor(radio, "small");
}

TEST(UIWidgetCallbacks, ADropdownPassesItselfAndTheChosenIndex) {
	WidgetWorld w;
	const auto record = [&w](const flecs::entity e, const int index) { w.Record(e, std::to_string(index)); };
	const auto dropdown = ui::CreateDropdown(w.World(), kWidget, {"a", "b"}, record);
	ui::CreateDropdown(w.World(), kOther, {"a", "b"}, record);
	w.Click(110.0F, 110.0F); // open
	const float second_row = kWidget.y + kWidget.h + dropdown.get<ui::Dropdown>().row_height * 1.5F;
	w.Click(110.0F, second_row);
	w.ExpectCalledFor(dropdown, "1");
}

TEST(UIWidgetCallbacks, ATextInputPassesItselfAndItsText) {
	WidgetWorld w;
	const auto record = [&w](const flecs::entity e, const std::string& v) { w.Record(e, v); };
	const auto field = ui::CreateTextInput(w.World(), kWidget, "", record);
	ui::CreateTextInput(w.World(), kOther, "", record);
	w.Click(110.0F, 110.0F);
	w.Sample().text = "hi";
	w.game.Step();
	w.ExpectCalledFor(field, "hi");
}

TEST(UIWidgetCallbacks, ATextInputPassesItselfAndItsTextOnSubmit) {
	WidgetWorld w;
	const auto field = ui::CreateTextInput(w.World(), kWidget, "");
	auto& input = field.get_mut<ui::TextInput>();
	input.text = "done";
	input.on_submit = [&w](const flecs::entity e, const std::string& v) { w.Record(e, v); };
	w.Click(110.0F, 110.0F);
	w.Sample().keys_down.set(KeyCode::Return);
	w.game.Step();
	w.ExpectCalledFor(field, "done");
}

TEST(UIWidgetCallbacks, ATextAreaPassesItselfAndItsText) {
	WidgetWorld w;
	const auto record = [&w](const flecs::entity e, const std::string& v) { w.Record(e, v); };
	const auto area = ui::CreateTextArea(w.World(), kWidget, "", record);
	ui::CreateTextArea(w.World(), kOther, "", record);
	w.Click(110.0F, 110.0F);
	w.Sample().text = "hi";
	w.game.Step();
	w.ExpectCalledFor(area, "hi");
}

} // namespace
