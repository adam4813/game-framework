// The SDL3 window's poll, on SDL's dummy video driver: a window with no screen and no GPU, fed events by hand.

#include <SDL3/SDL.h>
#include <gtest/gtest.h>
#include <imgui.h>

#include "engine/debug/imgui/imgui_debug_ui.hpp"
#include "engine/input/input.hpp"
#include "engine/window/sdl/sdl_window.hpp"

using engine::window::SdlWindow;

namespace {

class SdlWindowTest : public ::testing::Test {
protected:
	void SetUp() override {
		SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
		window.Init(1280, 720, "test");
		ASSERT_TRUE(window.IsOpen());
		ImGui::GetIO().IniFilename = nullptr;
		ui.SetVisible(true);
		Frame();
	}

	// Polls the window, then runs a debug UI frame, which is when ImGui reads what the poll gave it.
	engine::input::InputSample Frame() {
		const auto poll = window.Poll({}, ui);
		ui.BeginFrame(window.DebugUiSize(), 1.0F / 60.0F);
		ui.EndFrame();
		return poll.input;
	}

	static void Push(const SDL_EventType type, const Uint8 button, const SDL_WindowID window_id) {
		SDL_Event event{};
		event.type = type;
		event.button.windowID = window_id;
		event.button.button = button;
		event.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
		SDL_PushEvent(&event);
	}

	static SDL_WindowID WindowId() {
		SDL_Window** windows = SDL_GetWindows(nullptr);
		const SDL_WindowID id = SDL_GetWindowID(windows[0]);
		SDL_free(windows);
		return id;
	}

	SdlWindow window;
	engine::debug::ImGuiDebugUi ui; // closed before the window, as in the app
};

// SDL names no window (ID 0) for a release while the mouse is off the window, as off the canvas in a browser.
TEST_F(SdlWindowTest, AButtonReleasedOffTheWindowIsUpForTheGameAndTheDebugUi) {
	constexpr Uint8 kButtons[] = {SDL_BUTTON_LEFT, SDL_BUTTON_RIGHT, SDL_BUTTON_MIDDLE}; // in ImGui's order
	for (const Uint8 button : kButtons) {
		Push(SDL_EVENT_MOUSE_BUTTON_DOWN, button, WindowId());
	}
	const auto pressed = Frame();
	ASSERT_TRUE(pressed.left_down && pressed.right_down && pressed.middle_down);
	for (int i = 0; i < 3; ++i) {
		ASSERT_TRUE(ImGui::IsMouseDown(i)) << "ImGui button " << i;
	}

	for (const Uint8 button : kButtons) {
		Push(SDL_EVENT_MOUSE_BUTTON_UP, button, 0);
	}
	const auto released = Frame();
	EXPECT_FALSE(released.left_down || released.right_down || released.middle_down);
	for (int i = 0; i < 3; ++i) {
		EXPECT_FALSE(ImGui::IsMouseDown(i)) << "ImGui button " << i;
	}
}

} // namespace
