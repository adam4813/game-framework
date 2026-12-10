#ifdef ENGINE_DEBUG_UI

#include "raylib_imgui_input.hpp"

#include <imgui.h>
#include <raylib.h>

namespace engine::window {

namespace {

struct KeyMapping {
	int raylibKey;
	ImGuiKey imguiKey;
};

// clang-format off
constexpr KeyMapping kKeyMap[] = {
	{KEY_TAB, ImGuiKey_Tab}, {KEY_LEFT, ImGuiKey_LeftArrow}, {KEY_RIGHT, ImGuiKey_RightArrow},
	{KEY_UP, ImGuiKey_UpArrow}, {KEY_DOWN, ImGuiKey_DownArrow}, {KEY_PAGE_UP, ImGuiKey_PageUp},
	{KEY_PAGE_DOWN, ImGuiKey_PageDown}, {KEY_HOME, ImGuiKey_Home}, {KEY_END, ImGuiKey_End},
	{KEY_INSERT, ImGuiKey_Insert}, {KEY_DELETE, ImGuiKey_Delete}, {KEY_BACKSPACE, ImGuiKey_Backspace},
	{KEY_SPACE, ImGuiKey_Space}, {KEY_ENTER, ImGuiKey_Enter}, {KEY_ESCAPE, ImGuiKey_Escape},
	{KEY_APOSTROPHE, ImGuiKey_Apostrophe}, {KEY_COMMA, ImGuiKey_Comma}, {KEY_MINUS, ImGuiKey_Minus},
	{KEY_PERIOD, ImGuiKey_Period}, {KEY_SLASH, ImGuiKey_Slash}, {KEY_SEMICOLON, ImGuiKey_Semicolon},
	{KEY_EQUAL, ImGuiKey_Equal}, {KEY_LEFT_BRACKET, ImGuiKey_LeftBracket},
	{KEY_BACKSLASH, ImGuiKey_Backslash}, {KEY_RIGHT_BRACKET, ImGuiKey_RightBracket},
	{KEY_GRAVE, ImGuiKey_GraveAccent}, {KEY_CAPS_LOCK, ImGuiKey_CapsLock},
	{KEY_SCROLL_LOCK, ImGuiKey_ScrollLock}, {KEY_NUM_LOCK, ImGuiKey_NumLock},
	{KEY_KP_0, ImGuiKey_Keypad0}, {KEY_KP_1, ImGuiKey_Keypad1}, {KEY_KP_2, ImGuiKey_Keypad2},
	{KEY_KP_3, ImGuiKey_Keypad3}, {KEY_KP_4, ImGuiKey_Keypad4}, {KEY_KP_5, ImGuiKey_Keypad5},
	{KEY_KP_6, ImGuiKey_Keypad6}, {KEY_KP_7, ImGuiKey_Keypad7}, {KEY_KP_8, ImGuiKey_Keypad8},
	{KEY_KP_9, ImGuiKey_Keypad9}, {KEY_KP_DECIMAL, ImGuiKey_KeypadDecimal},
	{KEY_KP_DIVIDE, ImGuiKey_KeypadDivide}, {KEY_KP_MULTIPLY, ImGuiKey_KeypadMultiply},
	{KEY_KP_SUBTRACT, ImGuiKey_KeypadSubtract}, {KEY_KP_ADD, ImGuiKey_KeypadAdd},
	{KEY_KP_ENTER, ImGuiKey_KeypadEnter},
	{KEY_A, ImGuiKey_A}, {KEY_B, ImGuiKey_B}, {KEY_C, ImGuiKey_C}, {KEY_D, ImGuiKey_D},
	{KEY_E, ImGuiKey_E}, {KEY_F, ImGuiKey_F}, {KEY_G, ImGuiKey_G}, {KEY_H, ImGuiKey_H},
	{KEY_I, ImGuiKey_I}, {KEY_J, ImGuiKey_J}, {KEY_K, ImGuiKey_K}, {KEY_L, ImGuiKey_L},
	{KEY_M, ImGuiKey_M}, {KEY_N, ImGuiKey_N}, {KEY_O, ImGuiKey_O}, {KEY_P, ImGuiKey_P},
	{KEY_Q, ImGuiKey_Q}, {KEY_R, ImGuiKey_R}, {KEY_S, ImGuiKey_S}, {KEY_T, ImGuiKey_T},
	{KEY_U, ImGuiKey_U}, {KEY_V, ImGuiKey_V}, {KEY_W, ImGuiKey_W}, {KEY_X, ImGuiKey_X},
	{KEY_Y, ImGuiKey_Y}, {KEY_Z, ImGuiKey_Z},
	{KEY_ZERO, ImGuiKey_0}, {KEY_ONE, ImGuiKey_1}, {KEY_TWO, ImGuiKey_2}, {KEY_THREE, ImGuiKey_3},
	{KEY_FOUR, ImGuiKey_4}, {KEY_FIVE, ImGuiKey_5}, {KEY_SIX, ImGuiKey_6}, {KEY_SEVEN, ImGuiKey_7},
	{KEY_EIGHT, ImGuiKey_8}, {KEY_NINE, ImGuiKey_9},
	{KEY_F1, ImGuiKey_F1}, {KEY_F2, ImGuiKey_F2}, {KEY_F3, ImGuiKey_F3}, {KEY_F4, ImGuiKey_F4},
	{KEY_F5, ImGuiKey_F5}, {KEY_F6, ImGuiKey_F6}, {KEY_F7, ImGuiKey_F7}, {KEY_F8, ImGuiKey_F8},
	{KEY_F9, ImGuiKey_F9}, {KEY_F10, ImGuiKey_F10}, {KEY_F11, ImGuiKey_F11}, {KEY_F12, ImGuiKey_F12},
};
// clang-format on

} // namespace

void QueueImGuiInput(const std::span<const int> chars) {
	ImGuiIO& io = ImGui::GetIO();

	const auto [mx, my] = GetMousePosition();
	io.AddMousePosEvent(mx, my);
	io.AddMouseButtonEvent(0, IsMouseButtonDown(MOUSE_BUTTON_LEFT));
	io.AddMouseButtonEvent(1, IsMouseButtonDown(MOUSE_BUTTON_RIGHT));
	io.AddMouseButtonEvent(2, IsMouseButtonDown(MOUSE_BUTTON_MIDDLE));
	if (const auto [wx, wy] = GetMouseWheelMoveV(); wx != 0.0f || wy != 0.0f) {
		io.AddMouseWheelEvent(wx, wy);
	}

	io.AddKeyEvent(ImGuiMod_Ctrl, IsKeyDown(KEY_LEFT_CONTROL) || IsKeyDown(KEY_RIGHT_CONTROL));
	io.AddKeyEvent(ImGuiMod_Shift, IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT));
	io.AddKeyEvent(ImGuiMod_Alt, IsKeyDown(KEY_LEFT_ALT) || IsKeyDown(KEY_RIGHT_ALT));
	io.AddKeyEvent(ImGuiMod_Super, IsKeyDown(KEY_LEFT_SUPER) || IsKeyDown(KEY_RIGHT_SUPER));
	for (const auto& [raylibKey, imguiKey] : kKeyMap) {
		io.AddKeyEvent(imguiKey, IsKeyDown(raylibKey));
	}

	for (const int ch : chars) {
		io.AddInputCharacter(static_cast<unsigned int>(ch));
	}
}

} // namespace engine::window

#endif // ENGINE_DEBUG_UI
