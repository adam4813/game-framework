// The Action Map: a JSON asset's Actions, evaluated from their Bindings once per Frame, overridden and rebound by name.

#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "temp_directory.hpp"

namespace input = engine::input;
namespace KeyCode = engine::input::KeyCode;
using input::ActionValue;

namespace {

struct TestSceneTag {};
class TestScene final : public engine::scene::SceneBase {};

constexpr auto kAsset = R"({
	"actions": {
		"move": {
			"kind": "axis2d",
			"bindings": [
				{ "up": "W", "down": "S", "left": "A", "right": "D" },
				{ "up": "Up", "down": "Down", "left": "Left", "right": "Right" }
			]
		},
		"move_normalize": {
			"kind": "axis2d", "magnitude": "normalize",
			"bindings": [{ "up": "W", "down": "S", "left": "A", "right": "D" }]
		},
		"move_raw": {
			"kind": "axis2d", "magnitude": "raw",
			"bindings": [{ "up": "W", "down": "S", "left": "A", "right": "D" }]
		},
		"turn": {
			"kind": "axis1d",
			"bindings": [{ "negative": "Q", "positive": "E" }, { "positive": "R" }]
		},
		"confirm": { "kind": "button", "bindings": [{ "key": "Retrun" }, { "key": "Return" }, { "key": "W" }] },
		"fire": { "kind": "button", "bindings": [{ "mouse": "left" }] },
		"bogus": { "kind": "lever", "bindings": [{ "key": "B" }] }
	}
})";

// A headless world with kAsset loaded, in an active gameplay scene so its pausable pipeline is the one that runs.
struct ActionWorld {
	test_support::TempDirectory assets{"action_map"};
	test_support::EngineWorld engine{assets.Path().string()};
	flecs::world& world = engine.World();

	ActionWorld() {
		assets.Write("input/actions.json", kAsset);
		engine::scene::RegisterScene<TestSceneTag>(world, std::make_shared<TestScene>());
		engine::scene::ActivateScene<TestSceneTag>(world);
		EXPECT_TRUE(input::LoadActions(world, "input/actions.json"));
	}

	ActionValue Frame(const std::string& action) {
		engine.Step();
		return input::GetAction(world, action);
	}
};

void ExpectAxis(const ActionValue& value, const float x, const float y) {
	EXPECT_NEAR(value.axis.x, x, 1e-5F);
	EXPECT_NEAR(value.axis.y, y, 1e-5F);
}

TEST(ActionMap, TwoKeysForOneDirectionDoNotAddUp) {
	ActionWorld w;
	for (const int key : {KeyCode::W, KeyCode::Up, KeyCode::E, KeyCode::R}) {
		w.engine.Hold(key);
	}

	ExpectAxis(w.Frame("move"), 0.0F, 1.0F);
	ExpectAxis(w.Frame("move_raw"), 0.0F, 1.0F);
	ExpectAxis(w.Frame("turn"), 1.0F, 0.0F);
}

TEST(ActionMap, MagnitudeScalesADiagonalAndLeavesASingleKeyAlone) {
	ActionWorld w;
	constexpr float kHalfRoot2 = std::numbers::sqrt2_v<float> / 2.0F;
	w.engine.Hold(KeyCode::W);
	ExpectAxis(w.Frame("move"), 0.0F, 1.0F);
	ExpectAxis(w.Frame("move_normalize"), 0.0F, 1.0F);
	ExpectAxis(w.Frame("move_raw"), 0.0F, 1.0F);

	w.engine.Hold(KeyCode::D);
	ExpectAxis(w.Frame("move"), kHalfRoot2, kHalfRoot2); // clamp is the default
	ExpectAxis(w.Frame("move_normalize"), kHalfRoot2, kHalfRoot2);
	ExpectAxis(w.Frame("move_raw"), 1.0F, 1.0F);
}

TEST(ActionMap, ARepeatingActionIsPressedAgainWhileHeld) {
	ActionWorld w;
	w.assets.Write("input/repeat.json", R"({ "actions": { "list_move": {
		"kind": "axis1d", "trigger": "repeat", "repeat_delay": 0.5, "repeat_interval": 0.1,
		"bindings": [{ "negative": "Up", "positive": "Down" }]
	} } })");
	ASSERT_TRUE(input::LoadActions(w.world, "input/repeat.json"));
	int events = 0;
	input::FindAction(w.world, "list_move").observe<input::ActionPressed>([&events] { ++events; });
	const auto pressesIn = [&](const float seconds) {
		const int before = events;
		w.engine.Step(static_cast<int>(std::lround(seconds / 0.05F)), 0.05F);
		return events - before;
	};

	w.engine.Hold(KeyCode::Down);
	EXPECT_EQ(pressesIn(0.45F), 1); // the press alone, until the delay is over
	EXPECT_EQ(pressesIn(0.6F), 6);  // then one every interval

	w.engine.Hold(KeyCode::Up); // opposite keys cancel, so the axis is up
	EXPECT_EQ(pressesIn(0.5F), 0);
	w.engine.Release(KeyCode::Down);
	EXPECT_EQ(pressesIn(0.05F), 1);
}

TEST(ActionMap, MotionAndWheelGiveWhatMovedThisFrame) {
	ActionWorld w;
	constexpr auto kMouse = R"({ "actions": {
		"look": { "kind": "axis2d", "bindings": [{ "mouse": "motion", "scale": 0.5 }, { "right": "D" }] },
		"zoom": { "kind": "axis1d", "bindings": [{ "mouse": "wheel" }, { "mouse": "motion" }] }
	} })";
	w.assets.Write("input/mouse.json", kMouse);
	ASSERT_TRUE(input::LoadActions(w.world, "input/mouse.json"));
	EXPECT_EQ(input::GetMapBindings(w.world).actions.at("zoom").bindings.size(), 1U); // motion doesn't fit an axis1d

	auto& sample = w.world.get_mut<input::InputSample>();
	sample.raw_delta = {.x = 40.0F, .y = 10.0F}; // down the screen
	sample.wheel = {.x = 0.0F, .y = 3.0F};
	w.engine.Hold(KeyCode::D);
	ExpectAxis(w.Frame("look"), 21.0F, -5.0F); // unclamped, and the held key's 1 on top
	ExpectAxis(input::GetAction(w.world, "zoom"), 3.0F, 0.0F);

	sample = {};
	w.engine.Release(KeyCode::D);
	EXPECT_FALSE(w.Frame("look").down);

	const nlohmann::json saved = input::GetMapBindings(w.world);
	EXPECT_EQ(saved["actions"]["look"]["bindings"], nlohmann::json::parse(kMouse)["actions"]["look"]["bindings"]);
}

TEST(ActionMap, PressedAndReleasedLastOneFramePausedOrNot) {
	ActionWorld w;
	for (const bool paused : {false, true}) {
		if (paused) {
			w.world.add<engine::ecs::Paused>();
		}
		w.engine.Hold(KeyCode::Return);
		const auto first = w.Frame("confirm");
		const auto second = w.Frame("confirm");
		w.engine.Release(KeyCode::Return);
		const auto up = w.Frame("confirm");
		const auto after = w.Frame("confirm");

		EXPECT_TRUE(first.down && first.pressed) << "paused: " << paused;
		EXPECT_TRUE(second.down && !second.pressed) << "paused: " << paused;
		EXPECT_TRUE(!up.down && up.released) << "paused: " << paused;
		EXPECT_FALSE(after.released) << "paused: " << paused;
	}
}

TEST(ActionMap, InputTheUiCapturedDoesNotTriggerActions) {
	ActionWorld w;
	// The UI rewrites UICapture every Frame, so a test that sets it sees it in the next sample only.
	auto& sample = w.world.get_mut<input::InputSample>();
	sample.keys_down.set(KeyCode::Return);
	sample.left_down = true;
	w.world.set<input::UICapture>({.pointer = true, .keyboard = true});
	w.engine.Step();
	EXPECT_FALSE(input::GetAction(w.world, "confirm").down);
	EXPECT_FALSE(input::GetAction(w.world, "fire").down);

	sample.left_down = false; // a captured press stays captured until it is let go
	w.engine.Step();
	sample.left_down = true;
	w.engine.Step();
	EXPECT_TRUE(input::GetAction(w.world, "confirm").down);
	EXPECT_TRUE(input::GetAction(w.world, "fire").pressed);
}

TEST(ActionMap, ABadEntryIsSkippedAndTheRestLoads) {
	ActionWorld w;

	EXPECT_FALSE(input::FindAction(w.world, "bogus"));
	const auto map = input::GetMapBindings(w.world);
	EXPECT_TRUE(map.actions.contains("fire"));
	EXPECT_EQ(
		map.actions.at("confirm").bindings,
		(std::vector<input::Binding>{input::KeyBinding{KeyCode::Return}, input::KeyBinding{KeyCode::W}})
	);
}

TEST(ActionMap, BindingsAreReplacedSavedRestoredAndReset) {
	ActionWorld w;
	const auto defaults = input::GetMapBindings(w.world);
	ASSERT_TRUE(input::SetBindings(w.world, "confirm", {{input::KeyBinding{KeyCode::Space}}}));

	w.engine.Hold(KeyCode::Return);
	EXPECT_FALSE(w.Frame("confirm").down);
	w.engine.Hold(KeyCode::Space);
	EXPECT_TRUE(w.Frame("confirm").pressed);

	const auto remapped = input::GetMapBindings(w.world);
	const nlohmann::json saved = remapped;
	EXPECT_EQ(saved["actions"]["confirm"], nlohmann::json::parse(R"({ "bindings": [{ "key": "Space" }] })"));
	const auto asset = nlohmann::json::parse(kAsset);
	EXPECT_EQ(saved["actions"]["move"]["bindings"], asset["actions"]["move"]["bindings"]);
	EXPECT_EQ(saved["actions"]["turn"]["bindings"], asset["actions"]["turn"]["bindings"]);
	EXPECT_EQ(saved["actions"]["fire"]["bindings"], asset["actions"]["fire"]["bindings"]);

	EXPECT_TRUE(input::ResetBindings(w.world, "confirm"));
	EXPECT_EQ(input::GetMapBindings(w.world), defaults);

	input::SetMapBindings(w.world, saved.get<input::ActionMapBindings>());
	EXPECT_EQ(input::GetMapBindings(w.world), remapped);
}

TEST(ActionMap, AnEngineActionTakesItsBindingsFromTheAssetAndOutlivesIt) {
	ActionWorld w;
	w.assets.Write("input/engine.json", R"({ "actions": { "debug_draw": { "bindings": [{ "key": "F4" }] } } })");
	ASSERT_TRUE(input::LoadActions(w.world, "input/engine.json"));
	w.engine.Hold(KeyCode::F4);
	EXPECT_TRUE(w.Frame("debug_draw").pressed);

	ASSERT_TRUE(input::LoadActions(w.world, "input/actions.json"));
	EXPECT_FALSE(w.Frame("debug_draw").down);
	w.engine.Hold(KeyCode::F3);
	EXPECT_TRUE(w.Frame("debug_draw").pressed);
}

TEST(ActionMap, ReboundUiClickPressesAButtonWithoutGameplaySeeingTheMouse) {
	ActionWorld w;
	int clicks = 0;
	std::ignore = engine::ui::CreateButton(
		w.world,
		{.x = 100.0F, .y = 100.0F, .w = 50.0F, .h = 50.0F},
		"Go",
		[&clicks](const flecs::entity) { ++clicks; }
	);
	auto& sample = w.world.get_mut<input::InputSample>();
	sample.position = {.x = 110.0F, .y = 110.0F};
	w.engine.Step(2); // the hover captures the pointer from the next Frame on
	const auto click = [&](bool input::InputSample::* mouseButton) {
		sample.*mouseButton = true;
		w.engine.Step();
		const bool seen = input::GetAction(w.world, "fire").down;
		sample.*mouseButton = false;
		w.engine.Step();
		return seen;
	};

	EXPECT_FALSE(click(&input::InputSample::left_down));
	EXPECT_EQ(clicks, 1);

	input::SetBindings(w.world, input::kUiClickAction, {{input::MouseBinding{input::MouseButton::Right}}});
	click(&input::InputSample::left_down);
	EXPECT_EQ(clicks, 1);
	click(&input::InputSample::right_down);
	EXPECT_EQ(clicks, 2);
}

TEST(ActionMap, AnOverrideDrivesAnActionWithoutKeys) {
	ActionWorld w;
	const auto move = w.world.lookup("engine::input::actions::move");
	ASSERT_TRUE(move);

	move.set<input::ActionOverride>({.down = true, .axis = {0.5F, 0.0F}});
	const auto first = w.Frame("move");
	const auto second = w.Frame("move");
	move.remove<input::ActionOverride>();
	const auto removed = w.Frame("move");

	EXPECT_TRUE(first.down && first.pressed);
	ExpectAxis(first, 0.5F, 0.0F);
	EXPECT_TRUE(second.down && !second.pressed);
	EXPECT_TRUE(!removed.down && removed.released);
	ExpectAxis(removed, 0.0F, 0.0F);
}

TEST(ActionMap, ObserversHearEachEdgeOnceAndMayChangeTheWorld) {
	ActionWorld w;
	std::vector<std::string> all;
	int confirms = 0;
	w.world.observer<const input::Action>().event<input::ActionPressed>().each(
		[&all](const flecs::entity action, const input::Action&) {
			all.push_back("+" + std::string{action.name().c_str()});
		}
	);
	w.world.observer<const input::Action>().event<input::ActionReleased>().each(
		[&all](const flecs::entity action, const input::Action&) {
			all.push_back("-" + std::string{action.name().c_str()});
		}
	);
	const auto door = w.world.entity("Door");
	input::FindAction(w.world, "confirm").observe<input::ActionPressed>([&] {
		++confirms;
		EXPECT_TRUE(input::GetAction(w.world, "confirm").pressed);
		door.destruct();
		w.world.entity("Opened");
	});

	w.engine.Hold(KeyCode::Return);
	w.engine.Step(2);
	w.engine.Release(KeyCode::Return);
	w.engine.Step(2);
	const auto fire = input::FindAction(w.world, "fire");
	fire.set<input::ActionOverride>({.down = true});
	w.engine.Step(2);
	fire.remove<input::ActionOverride>();
	w.engine.Step(2);

	EXPECT_EQ(all, (std::vector<std::string>{"+confirm", "-confirm", "+fire", "-fire"}));
	EXPECT_EQ(confirms, 1);
	EXPECT_FALSE(door.is_alive());
	EXPECT_TRUE(w.world.lookup("Opened"));
}

// What the test script read from GetAction.
struct ActionProbe {
	bool down{false};
	float x{0.0F};
};

TEST(ActionMap, AScriptReadsAnActionByName) {
	ActionWorld w;
	w.world.component<ActionProbe>().member<bool>("down").member<float>("x");
	engine::scripting::RegisterComponentForScripts(w.world, w.world.component<ActionProbe>());
	const auto probe = w.world.entity("Probe").set<ActionProbe>({});
	w.world.entity().child_of(probe).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void Tick(Entity self, float dt) {
			ActionProbe@ p = self.GetActionProbe();
			ActionValue move = GetAction("move");
			p.down = move.down;
			p.x = move.axis.x;
		}
	)"});

	w.engine.Hold(KeyCode::D);
	w.engine.Step(3);

	EXPECT_TRUE(probe.get<ActionProbe>().down);
	EXPECT_FLOAT_EQ(probe.get<ActionProbe>().x, 1.0F);
}

} // namespace
