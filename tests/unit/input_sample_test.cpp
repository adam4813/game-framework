// Input as data: the window's poll fills the InputSample, InputPoll copies it into InputState, and the cursor lock is a
// request (CursorLock) the poll is handed and a state it reports in the sample.

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "engine/app/app.hpp"
#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::input::CursorLock;
using engine::input::InputSample;
using engine::input::InputState;
using engine::input::TypedText;
namespace KeyCode = engine::input::KeyCode;

namespace {

// A headless world whose window poll the test plays, by writing the InputSample before each Frame.
struct SampleWorld {
	test_support::EngineWorld engine;
	flecs::world& world = engine.World();
	InputState seen{};
	std::string typed;

	// Records the input mid-Frame, as game logic reads it.
	SampleWorld() {
		world.system("Probe").kind(flecs::OnUpdate).run([this](const flecs::iter& it) {
			seen = it.stage().get<InputState>();
			typed = it.stage().get<TypedText>().text;
		});
	}

	InputSample& Sample() const { return world.get_mut<InputSample>(); }
	const InputState& Frame() {
		engine.Step();
		return seen;
	}
};

TEST(InputSample, AKeyInTheSampleIsDownAndPressedOnItsFirstFrame) {
	SampleWorld w;
	w.Sample().keys_down.set(KeyCode::W);
	EXPECT_TRUE(w.Frame().IsKeyDown(KeyCode::W));
	EXPECT_TRUE(w.seen.WasKeyPressed(KeyCode::W));
	EXPECT_FALSE(w.seen.IsKeyDown(KeyCode::A));

	EXPECT_TRUE(w.Frame().IsKeyDown(KeyCode::W));
	EXPECT_FALSE(w.seen.WasKeyPressed(KeyCode::W));

	w.Sample().keys_down.reset(KeyCode::W);
	EXPECT_FALSE(w.Frame().IsKeyDown(KeyCode::W));
}

TEST(InputSample, AnAutoRepeatReachesAHeldKeyWithoutASecondPress) {
	SampleWorld w;
	w.Sample().keys_down.set(KeyCode::Backspace);
	w.Frame();

	w.Sample().key_presses.set(KeyCode::Backspace);
	EXPECT_TRUE(w.Frame().WasKeyPressedOrRepeated(KeyCode::Backspace));
	EXPECT_FALSE(w.seen.WasKeyPressed(KeyCode::Backspace));
}

TEST(InputSample, MouseAndTextAreCopied) {
	SampleWorld w;
	w.Sample() = {
		.right_down = true,
		.position = {.x = 300.0F, .y = 200.0F},
		.delta = {.x = 5.0F, .y = -2.0F},
		.raw_delta = {.x = 10.0F, .y = -4.0F},
		.wheel = {.x = 0.0F, .y = 3.0F},
		.text = "hi",
	};

	const auto& mouse = w.Frame().mouse;
	EXPECT_FALSE(mouse.left.state);
	EXPECT_TRUE(mouse.right.pressed);
	EXPECT_FALSE(mouse.middle.state);
	EXPECT_EQ(mouse.window_position.x, 300.0F);
	EXPECT_EQ(mouse.window_position.y, 200.0F);
	EXPECT_EQ(mouse.relative.x, 5.0F);
	EXPECT_EQ(mouse.relative.y, -2.0F);
	EXPECT_EQ(mouse.raw_relative.x, 10.0F);
	EXPECT_EQ(mouse.raw_relative.y, -4.0F);
	EXPECT_EQ(mouse.scroll.y, 3.0F);
	EXPECT_EQ(w.typed, "hi");
}

// A window that grants or refuses the lock, as a browser may, and records what it was asked for.
class LockingWindow final : public engine::window::IWindow {
public:
	bool grants{true};
	bool asked{false};

	engine::window::WindowPoll Poll(const CursorLock& cursor_lock, engine::debug::IDebugUiBackend&) override {
		asked = cursor_lock.wanted;
		return {.state = {}, .clock = {}, .input = {.cursor_locked = grants && asked}};
	}
};

struct LockWorld {
	engine::EngineContext ctx{std::make_unique<LockingWindow>()};
	LockingWindow& window = static_cast<LockingWindow&>(*ctx.GetWindow());
	flecs::world& world = *ctx.GetWorld();
	engine::App app{&ctx};

	bool LockedAfterFrame() {
		app.Tick();
		return world.get<InputSample>().cursor_locked;
	}
};

TEST(CursorLock, TheWindowIsAskedForTheLockAndReportsIt) {
	LockWorld w;
	EXPECT_FALSE(w.LockedAfterFrame());
	EXPECT_FALSE(w.window.asked);

	w.world.set<CursorLock>({.wanted = true});
	EXPECT_TRUE(w.LockedAfterFrame());
	EXPECT_TRUE(w.window.asked);

	w.world.set<CursorLock>({.wanted = false});
	EXPECT_FALSE(w.LockedAfterFrame());
}

TEST(CursorLock, ALockTheWindowRefusesOrDropsIsReportedUnlocked) {
	LockWorld w;
	w.world.set<CursorLock>({.wanted = true});
	ASSERT_TRUE(w.LockedAfterFrame());

	w.window.grants = false; // the browser's Esc
	EXPECT_FALSE(w.LockedAfterFrame());
	EXPECT_TRUE(w.world.get<CursorLock>().wanted) << "the request is the game's to change";
}

TEST(CursorLock, AHeadlessWorldHasAnEmptySampleAndNeverLocks) {
	engine::EngineContext ctx;
	auto& world = *ctx.GetWorld();
	const engine::App app{&ctx};
	world.set<CursorLock>({.wanted = true});
	app.Tick();

	const auto& sample = world.get<InputSample>();
	EXPECT_FALSE(sample.cursor_locked);
	EXPECT_TRUE(sample.keys_down.none());
	EXPECT_TRUE(sample.text.empty());
	EXPECT_EQ(sample.raw_delta.x, 0.0F);
}

// Where a test script writes what IsCursorLocked returned.
struct LockProbe {
	bool locked{false};
};

TEST(CursorLock, AScriptAsksForTheLockAndReadsIt) {
	LockWorld w;
	w.world.component<LockProbe>().member(&LockProbe::locked, "locked");
	engine::scripting::RegisterComponentForScripts(w.world, w.world.component<LockProbe>());
	const auto prober = w.world.entity("Prober").set<LockProbe>({});
	w.world.entity().child_of(prober).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void Tick(Entity self, float dt) {
			SetCursorLock(true);
			LockProbe@ p = self.GetLockProbe();
			p.locked = IsCursorLocked();
		}
	)"});

	for (int i = 0; i < 4; ++i) {
		w.app.Tick();
	}
	EXPECT_TRUE(w.world.get<CursorLock>().wanted);
	EXPECT_TRUE(prober.get<LockProbe>().locked);
}

} // namespace
