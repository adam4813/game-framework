#include <memory>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::input::InputState;
using engine::input::KeyCodeFromName;
using engine::input::KeyOverride;
namespace KeyCode = engine::input::KeyCode;

namespace {

TEST(KeyNames, KeyCodeConstantNamesResolveToTheirCodes) {
	EXPECT_EQ(KeyCodeFromName("W"), KeyCode::W);
	EXPECT_EQ(KeyCodeFromName("Up"), KeyCode::Up);
	EXPECT_EQ(KeyCodeFromName("LeftShift"), KeyCode::LeftShift);
	EXPECT_EQ(KeyCodeFromName("Key7"), KeyCode::Key7);
	EXPECT_EQ(KeyCodeFromName("F12"), KeyCode::F12);
	EXPECT_FALSE(KeyCodeFromName("w").has_value());
	EXPECT_FALSE(KeyCodeFromName("Shift").has_value());
}

// The keyless HeadlessPlatform never reports a key, so anything down came from the override.
struct OverrideWorld {
	test_support::EngineWorld engine;
	flecs::world& world = engine.World();
	InputState seen{};

	// Records InputState mid-Frame (as game logic reads it), after the InputPoll sample and before the Frame reset.
	OverrideWorld() {
		world.system("Probe").kind(flecs::OnUpdate).run([this](const flecs::iter& it) {
			seen = it.world().get<InputState>();
		});
	}

	InputState Frame() {
		engine.Step();
		return seen;
	}
};

TEST(KeyOverride, HeldKeysAreDownAndPressOnTheFirstFrameOnly) {
	OverrideWorld w;
	w.world.set<KeyOverride>({.held = "D LeftShift"});

	const auto first = w.Frame();
	const auto second = w.Frame();

	EXPECT_TRUE(first.IsKeyDown(KeyCode::D));
	EXPECT_TRUE(first.WasKeyPressed(KeyCode::LeftShift));
	EXPECT_TRUE(second.IsKeyDown(KeyCode::LeftShift));
	EXPECT_FALSE(second.WasKeyPressed(KeyCode::LeftShift));
	EXPECT_FALSE(first.IsKeyDown(KeyCode::A));
}

TEST(KeyOverride, ClearingTheOverrideReleasesTheKeys) {
	OverrideWorld w;
	w.world.set<KeyOverride>({.held = "D"});
	w.Frame();

	w.world.set<KeyOverride>({});
	const auto released = w.Frame();

	EXPECT_FALSE(released.IsKeyDown(KeyCode::D));
}

TEST(EngineWorldKeys, TapIsPressedForExactlyOneFrame) {
	OverrideWorld w;

	w.engine.Tap(KeyCode::Space);
	const auto tapped = w.Frame();
	const auto after = w.Frame();

	EXPECT_TRUE(tapped.WasKeyPressed(KeyCode::Space));
	EXPECT_TRUE(tapped.IsKeyDown(KeyCode::Space));
	EXPECT_FALSE(after.WasKeyPressed(KeyCode::Space));
	EXPECT_FALSE(after.IsKeyDown(KeyCode::Space));
}

TEST(EngineWorldKeys, HoldIsDownAcrossFramesUntilReleased) {
	OverrideWorld w;

	w.engine.Hold(KeyCode::W);
	w.engine.Hold(KeyCode::LeftShift);
	const auto first = w.Frame();
	const auto second = w.Frame();
	const auto third = w.Frame();
	w.engine.Release(KeyCode::W);
	const auto released = w.Frame();

	EXPECT_TRUE(first.WasKeyPressed(KeyCode::W));
	EXPECT_TRUE(second.IsKeyDown(KeyCode::W));
	EXPECT_TRUE(third.IsKeyDown(KeyCode::W));
	EXPECT_FALSE(second.WasKeyPressed(KeyCode::W));
	EXPECT_FALSE(third.WasKeyPressed(KeyCode::W));
	EXPECT_FALSE(released.IsKeyDown(KeyCode::W));
	EXPECT_TRUE(released.IsKeyDown(KeyCode::LeftShift));
}

TEST(EngineWorldKeys, TappingAHeldKeyLeavesItHeld) {
	OverrideWorld w;
	w.engine.Hold(KeyCode::W);
	w.Frame();

	w.engine.Tap(KeyCode::W);
	w.Frame();
	const auto after = w.Frame();

	EXPECT_TRUE(after.IsKeyDown(KeyCode::W));
}

} // namespace
