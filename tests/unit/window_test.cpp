// The Window: what a headless world reads with no setup, the settings a game writes, and the events raised after the
// poll.

#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "engine/app/app.hpp"
#include "engine/engine.hpp"
#include "temp_directory.hpp"

using engine::core::AssetRoot;
using engine::window::Canvas;
using engine::window::CloseRequested;
using engine::window::CursorLockChanged;
using engine::window::FocusChanged;
using engine::window::FrameClock;
using engine::window::FrameRateMode;
using engine::window::IWindow;
using engine::window::QuitRequest;
using engine::window::WindowResized;
using engine::window::WindowSettings;
using engine::window::WindowState;
using test_support::TempDirectory;

namespace {

// ── A headless world ──

TEST(HeadlessWindow, TheClockCanvasAndAssetRootAreReadableWithNoSetup) {
	const engine::EngineContext ctx;
	const auto& world = *ctx.GetWorld();

	EXPECT_FLOAT_EQ(world.get<FrameClock>().dt, 1.0F / 60.0F);
	EXPECT_EQ(world.get<Canvas>().width, 1280);
	EXPECT_EQ(world.get<Canvas>().height, 720);
	EXPECT_EQ(world.get<AssetRoot>().path, ".");
}

TEST(HeadlessWindow, TheCanvasKeepsTheSizeGivenAtInit) {
	auto window = std::make_unique<IWindow>();
	window->Init(640, 360, "test");
	engine::EngineContext ctx{std::move(window)};
	const engine::App app{&ctx};

	app.Tick();

	EXPECT_EQ(ctx.GetWorld()->get<Canvas>().width, 640);
	EXPECT_EQ(ctx.GetWorld()->get<Canvas>().height, 360);
}

TEST(HeadlessWindow, TheClockTicksASixtiethOfASecondAFrame) {
	engine::EngineContext ctx;
	const engine::App app{&ctx};

	for (int i = 0; i < 60; ++i) {
		app.Tick();
	}

	EXPECT_FLOAT_EQ(ctx.GetWorld()->get<FrameClock>().dt, 1.0F / 60.0F);
	EXPECT_NEAR(ctx.GetWorld()->get<FrameClock>().time, 1.0, 1e-4);
}

TEST(HeadlessWindow, TheClockHoldsThisFramesDtBetweenPollFrameAndRunFrame) {
	engine::EngineContext ctx;
	const engine::App app{&ctx};
	const auto& clock = ctx.GetWorld()->get<FrameClock>();
	ASSERT_DOUBLE_EQ(clock.time, 0.0);

	app.PollFrame();

	// A Game stepping its own world before the Frame reads this Frame's dt here, not the last one.
	EXPECT_FLOAT_EQ(clock.dt, 1.0F / 60.0F);
	EXPECT_NEAR(clock.time, 1.0 / 60.0, 1e-6);

	app.RunFrame();

	EXPECT_NEAR(clock.time, 1.0 / 60.0, 1e-6);
}

TEST(HeadlessWindow, PollFrameThenRunFrameIsOneTick) {
	engine::EngineContext split_ctx;
	engine::EngineContext tick_ctx;
	const engine::App split_app{&split_ctx};
	const engine::App tick_app{&tick_ctx};

	for (int i = 0; i < 10; ++i) {
		split_app.PollFrame();
		split_app.RunFrame();
		tick_app.Tick();
	}

	EXPECT_DOUBLE_EQ(split_ctx.GetWorld()->get<FrameClock>().time, tick_ctx.GetWorld()->get<FrameClock>().time);
	EXPECT_FLOAT_EQ(split_ctx.GetWorld()->get<FrameClock>().dt, tick_ctx.GetWorld()->get<FrameClock>().dt);
}

TEST(HeadlessWindow, AnAssetPathResolvesAgainstTheGivenDirectory) {
	const engine::EngineContext ctx{std::make_unique<IWindow>("/srv/game/assets")};

	EXPECT_EQ(
		engine::core::ResolvePath(ctx.GetWorld()->get<engine::core::AssetRoot>(), "models/room.glb"),
		"/srv/game/assets/models/room.glb"
	);
}

TEST(HeadlessWindow, AWorldLoadsALevelFileByAssetPath) {
	const TempDirectory assets{"window_test_assets"};
	assets.Write(
		"levels/beacon.json",
		R"({"entities": [{"name": "Beacon", "components": {"transform": {"position": [1.0, 2.0, 3.0]}}}]})"
	);
	engine::EngineContext ctx{std::make_unique<IWindow>(assets.Path().generic_string())};
	auto& world = *ctx.GetWorld();

	ASSERT_EQ(engine::level::LoadLevel(world, "levels/beacon.json"), 1);

	const auto beacon = world.lookup("Beacon");
	ASSERT_TRUE(beacon.is_valid());
	EXPECT_EQ(beacon.get<engine::spatial::Transform>().position, glm::vec3(1.0F, 2.0F, 3.0F));
}

TEST(HeadlessWindow, AWorldRunsAScriptFileByAssetPath) {
	const TempDirectory assets{"window_test_script"};
	assets.Write("scripts/mark.as", "void OnInit(Entity self) {}");
	engine::EngineContext ctx{std::make_unique<IWindow>(assets.Path().generic_string())};
	const engine::App app{&ctx};
	const auto host = ctx.GetWorld()->entity();
	const auto script = ctx.GetWorld()->entity().child_of(host).set<engine::scripting::ScriptComponent>(
		{.source_path = "scripts/mark.as"}
	);

	app.Tick();

	EXPECT_EQ(script.get<engine::scripting::ScriptComponent>().error_message, "");
	EXPECT_TRUE(script.get<engine::scripting::ScriptComponent>().initialized);
}

TEST(ResolvePath, PutsARelativePathUnderTheRootAndKeepsEveryOther) {
	const AssetRoot root{.path = "/srv/game/assets"};
	const std::string absolute = (std::filesystem::temp_directory_path() / "x.png").string();

	EXPECT_EQ(engine::core::ResolvePath(root, "ui/x.png"), "/srv/game/assets/ui/x.png");
	EXPECT_EQ(engine::core::ResolvePath(root, "/srv/game/assets/ui/x.png"), "/srv/game/assets/ui/x.png");
	EXPECT_EQ(engine::core::ResolvePath(root, absolute), absolute);
	EXPECT_EQ(engine::core::ResolvePath(root, ""), "");
}

TEST(ResolvePath, ResolvingTwiceChangesNothingUnderTheDefaultRoot) {
	const std::string once = engine::core::ResolvePath(AssetRoot{}, "ui/x.png");

	EXPECT_EQ(once, "./ui/x.png");
	EXPECT_EQ(engine::core::ResolvePath(AssetRoot{}, once), once);
}

// ── Settings ──

TEST(WindowSettings, AChangeIsAppliedAtTheNextFrame) {
	engine::EngineContext ctx;
	const auto& world = *ctx.GetWorld();
	const engine::App app{&ctx};
	app.Tick();
	EXPECT_FALSE(ctx.GetWindow()->AppliedSettings().fullscreen);
	EXPECT_EQ(ctx.GetWindow()->AppliedSettings().frame_rate.cap, 60);

	world.set<WindowSettings>({.fullscreen = true, .frame_rate = {.mode = FrameRateMode::Capped, .cap = 144}});
	app.Tick();
	EXPECT_TRUE(ctx.GetWindow()->AppliedSettings().fullscreen);
	EXPECT_EQ(ctx.GetWindow()->AppliedSettings().frame_rate.cap, 144);
}

// A window whose next poll a test writes, recording the settings it is told to apply.
class ScriptedWindow final : public IWindow {
public:
	engine::window::WindowPoll next{};
	std::vector<bool> fullscreen_calls;
	int frame_rate_calls{0};

	engine::window::WindowPoll Poll(const engine::input::CursorLock&, engine::debug::IDebugUiBackend&) override {
		// The player presses the close button once; it isn't held.
		return std::exchange(next, {.state = next.state, .clock = next.clock, .input = next.input});
	}

protected:
	void SetFullscreen(const bool fullscreen) override { fullscreen_calls.push_back(fullscreen); }
	void SetFrameRate(const engine::window::FrameRate&) override { ++frame_rate_calls; }
};

struct WindowWorld {
	engine::EngineContext ctx{std::make_unique<ScriptedWindow>()};
	ScriptedWindow& window = static_cast<ScriptedWindow&>(*ctx.GetWindow());
	flecs::world& world = *ctx.GetWorld();
	engine::App app{&ctx};
};

TEST(WindowSettings, OnlyWhatChangedIsApplied) {
	WindowWorld w;
	w.app.Tick();
	EXPECT_TRUE(w.window.fullscreen_calls.empty()) << "a window opens with the default settings";

	w.world.get_mut<WindowSettings>().fullscreen = true;
	w.app.Tick();
	w.app.Tick();
	EXPECT_EQ(w.window.fullscreen_calls, std::vector{true});
	EXPECT_EQ(w.window.frame_rate_calls, 0);
}

// ── Events ──

TEST(WindowEvents, AResizeIsRaisedOnceAndLeavesTheCanvasAlone) {
	WindowWorld w;
	std::vector<std::pair<int, int>> sizes;
	w.world.observer<const WindowState>().event<WindowResized>().each(
		[&sizes](flecs::iter& it, size_t, const WindowState& state) {
			const auto& resized = *it.param<WindowResized>();
			EXPECT_EQ(state.width, resized.width) << "the state holds the new size when the event is raised";
			sizes.emplace_back(resized.width, resized.height);
		}
	);
	w.app.Tick();
	EXPECT_TRUE(sizes.empty()) << "a window opens at its Canvas size";

	w.window.next.state = {.width = 1920, .height = 1080};
	w.app.Tick();
	w.app.Tick();
	EXPECT_EQ(sizes, (std::vector<std::pair<int, int>>{{1920, 1080}}));
	EXPECT_EQ(w.world.get<Canvas>().width, 1280);
}

TEST(WindowEvents, LosingAndRegainingFocusIsRaised) {
	WindowWorld w;
	std::vector<bool> focus;
	w.world.observer<const WindowState>().event<FocusChanged>().each(
		[&focus](flecs::iter& it, size_t, const WindowState&) { focus.push_back(it.param<FocusChanged>()->focused); }
	);
	w.app.Tick();
	w.window.next.state.focused = false;
	w.app.Tick();
	w.app.Tick();
	w.window.next.state.focused = true;
	w.app.Tick();
	EXPECT_EQ(focus, (std::vector{false, true}));
}

TEST(WindowEvents, TheCursorLockChangingIsRaisedWithThisFramesInput) {
	WindowWorld w;
	std::vector<bool> locks;
	w.world.observer<const WindowState>().event<CursorLockChanged>().each(
		[&locks](flecs::iter& it, size_t, const WindowState&) {
			const bool locked = it.param<CursorLockChanged>()->locked;
			EXPECT_EQ(it.stage().get<engine::input::InputSample>().cursor_locked, locked);
			locks.push_back(locked);
		}
	);
	w.window.next.input.cursor_locked = true;
	w.app.Tick();
	w.app.Tick();
	w.window.next.input.cursor_locked = false; // the browser's Esc
	w.app.Tick();
	EXPECT_EQ(locks, (std::vector{true, false}));
}

TEST(WindowEvents, AnEventIsRaisedBeforeTheFramesSystemsRun) {
	WindowWorld w;
	std::vector<std::string> order;
	w.world.observer<const WindowState>().event<WindowResized>().each(
		[&order](const flecs::iter&, size_t, const WindowState&) { order.emplace_back("resized"); }
	);
	w.world.system("Probe").kind(flecs::OnUpdate).run([&order](const flecs::iter&) { order.emplace_back("system"); });
	w.window.next.state.width = 800;
	w.app.Tick();
	EXPECT_EQ(order, (std::vector<std::string>{"resized", "system"}));
}

// ── Closing ──

TEST(CloseRequest, TheGameQuitsWhenNothingObjects) {
	WindowWorld w;
	w.app.Tick();
	EXPECT_FALSE(w.app.QuitRequested());

	w.window.next.close_requested = true;
	w.app.Tick();
	EXPECT_TRUE(w.app.QuitRequested());
}

TEST(CloseRequest, AHandlerKeepsTheGameOpenUntilTheGameQuitsItself) {
	WindowWorld w;
	int asked = 0;
	w.world.observer<const WindowState>().event<CloseRequested>().each(
		[&asked](flecs::iter& it, size_t, const WindowState&) {
			++asked;
			it.stage().set<QuitRequest>({.wanted = false});
		}
	);
	w.window.next.close_requested = true;
	w.app.Tick();
	w.app.Tick();
	EXPECT_EQ(asked, 1);
	EXPECT_FALSE(w.app.QuitRequested());

	w.world.set<QuitRequest>({.wanted = true}); // the player confirmed
	w.app.Tick();
	EXPECT_EQ(asked, 1) << "a quit the game asked for isn't a close request";
	EXPECT_TRUE(w.app.QuitRequested());
}

// ── Scripts ──

// Where a test script writes what it read.
struct WindowProbe {
	int canvas_width{0};
	float dt{0.0F};
	double time{0.0};
};

TEST(WindowScript, AScriptReadsTheClockAndCanvasAndWritesItsRequests) {
	WindowWorld w;
	w.world.component<WindowProbe>().member<int>("canvas_width").member<float>("dt").member<double>("time");
	engine::scripting::RegisterComponentForScripts(w.world, w.world.component<WindowProbe>());
	const auto prober = w.world.entity("Prober").set<WindowProbe>({});
	w.world.entity().child_of(prober).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void Tick(Entity self, float dt) {
			WindowProbe@ p = self.GetWindowProbe();
			p.canvas_width = GetCanvas().width;
			p.dt = GetFrameClock().dt;
			p.time = GetFrameClock().time;
			SetFullscreen(true);
			SetQuit(true);
		}
	)"});

	// Past a float's precision, so reading it as a float would lose the fraction.
	constexpr double kTime = 100000000.25;
	w.window.next.clock.time = kTime;
	for (int i = 0; i < 4; ++i) {
		w.app.Tick();
	}
	EXPECT_EQ(prober.get<WindowProbe>().canvas_width, 1280);
	EXPECT_FLOAT_EQ(prober.get<WindowProbe>().dt, 1.0F / 60.0F);
	EXPECT_DOUBLE_EQ(prober.get<WindowProbe>().time, kTime);
	EXPECT_EQ(w.window.fullscreen_calls, std::vector{true});
	EXPECT_TRUE(w.app.QuitRequested());
}

} // namespace
