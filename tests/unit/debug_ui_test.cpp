// The debug UI module: what a headless world gets with no setup, a backend's capture withholding input from the game,
// and its frame reaching the RenderFrame.

#include <memory>
#include <utility>

#include <gtest/gtest.h>

#include "engine/app/app.hpp"
#include "engine/engine.hpp"

using engine::debug::GetDebugUi;
using engine::debug::IDebugUiBackend;
using engine::input::InputSample;
using engine::input::InputState;

namespace {

// ── A headless world ──

TEST(HeadlessDebugUi, AWorldGetsTheNullDebugUiWithNoSetup) {
	engine::EngineContext ctx;
	auto& world = *ctx.GetWorld();
	auto& ui = GetDebugUi(world);

	ui.SetVisible(true);
	EXPECT_FALSE(ui.IsVisible()) << "there is nothing to show";

	int clicks = 0;
	int panels = 0;
	world.system("Panel").kind(flecs::OnUpdate).run([&](const flecs::iter& it) {
		auto& panel_ui = GetDebugUi(it.stage());
		++panels;
		if (panel_ui.BeginPanel("Panel") || panel_ui.Button("Click")) {
			++clicks;
		}
		panel_ui.EndPanel();
	});
	engine::fixed_step::RunFrame(world, 1.0F / 60.0F);

	EXPECT_EQ(panels, 1);
	EXPECT_EQ(clicks, 0);
	EXPECT_EQ(world.get<engine::render::RenderFrame>().debug_ui, nullptr);
}

// ── A world with a backend ──

// A debug UI that captures what a test says, and records its frames.
class ScriptedDebugUi final : public IDebugUiBackend {
public:
	bool mouse{false};
	bool keyboard{false};
	glm::vec2 display_size{0.0F};
	int begun{0};
	int finished{0};

	void BeginFrame(const glm::vec2 size, float) override {
		display_size = size;
		++begun;
	}
	const ImDrawData* FinishFrame() override {
		++finished;
		return nullptr;
	}
	[[nodiscard]] bool CapturesMouse() const override { return mouse; }
	[[nodiscard]] bool CapturesKeyboard() const override { return keyboard; }
};

struct DebugUiWorld {
	engine::EngineContext ctx;
	flecs::world& world = *ctx.GetWorld();
	ScriptedDebugUi& ui = Install();
	float scrolled{0.0F}; // the wheel as gameplay saw it: InputState drops it at the end of the Frame

	DebugUiWorld() {
		world.system("ReadScroll").kind(flecs::OnUpdate).run([this](const flecs::iter& it) {
			scrolled = it.stage().get<InputState>().mouse.scroll.y;
		});
	}

	// One Frame with W, the left button and the wheel in use.
	const InputState& FrameOfInput() {
		InputSample sample;
		sample.keys_down.set(engine::input::KeyCode::W);
		sample.left_down = true;
		sample.wheel.y = 3.0F;
		world.set<InputSample>(sample);
		engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
		return world.get<InputState>();
	}

private:
	ScriptedDebugUi& Install() {
		auto backend = std::make_unique<ScriptedDebugUi>();
		auto& installed = *backend;
		engine::debug::SetBackend(world, std::move(backend));
		return installed;
	}
};

TEST(DebugUiCapture, TheGameSeesInputTheDebugUiLeavesAlone) {
	DebugUiWorld w;
	const auto& input = w.FrameOfInput();

	EXPECT_TRUE(input.IsKeyDown(engine::input::KeyCode::W));
	EXPECT_TRUE(input.mouse.left.state);
	EXPECT_EQ(w.scrolled, 3.0F);
}

TEST(DebugUiCapture, TheMouseOverAPanelIsWithheldFromTheGame) {
	DebugUiWorld w;
	w.ui.mouse = true;
	const auto& input = w.FrameOfInput();

	EXPECT_FALSE(input.mouse.left.state);
	EXPECT_EQ(w.scrolled, 0.0F);
	EXPECT_TRUE(input.IsKeyDown(engine::input::KeyCode::W)) << "the keyboard stays with the game";
}

TEST(DebugUiCapture, TypingInAPanelIsWithheldFromTheGame) {
	DebugUiWorld w;
	w.ui.keyboard = true;
	const auto& input = w.FrameOfInput();

	EXPECT_FALSE(input.IsKeyDown(engine::input::KeyCode::W));
	EXPECT_TRUE(input.mouse.left.state) << "the mouse stays with the game";
}

TEST(DebugUiCapture, RemovingTheBackendGivesTheInputBack) {
	DebugUiWorld w;
	w.ui.mouse = true;
	w.ui.keyboard = true;
	ASSERT_FALSE(w.FrameOfInput().IsKeyDown(engine::input::KeyCode::W));

	engine::debug::SetBackend(w.world, nullptr); // w.ui is gone from here on
	const auto& input = w.FrameOfInput();

	EXPECT_TRUE(input.IsKeyDown(engine::input::KeyCode::W));
	EXPECT_TRUE(input.mouse.left.state);
}

TEST(DebugUiFrame, AppOpensOneAtTheCanvasSizeAndFinishesIt) {
	auto window = std::make_unique<engine::window::IWindow>();
	window->Init(640, 360, "test");
	engine::EngineContext ctx{std::move(window)};
	auto backend = std::make_unique<ScriptedDebugUi>();
	const auto& ui = *backend;
	engine::debug::SetBackend(*ctx.GetWorld(), std::move(backend));

	engine::App{&ctx}.Tick();

	EXPECT_EQ(ui.begun, 1);
	EXPECT_EQ(ui.display_size, glm::vec2(640.0F, 360.0F));
	EXPECT_GE(ui.finished, 1);
}

} // namespace
