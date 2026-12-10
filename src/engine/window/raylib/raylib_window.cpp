#include "raylib_window.hpp"

#include <algorithm>
#include <string>
#include <vector>

#include <raylib.h>
#include <rlgl.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/html5.h>
#endif

#include "engine/input/input.hpp"
#include "engine/platform/debug_ui.hpp"
#include "engine/platform/raylib/rl_imgui.hpp"
#include "engine/profiling/profiling.hpp"
#include "raylib_canvas.hpp"

namespace engine::window {

namespace {

// The last CursorLock request passed on to raylib.
bool g_cursor_lock_asked = false;

// The logical canvas everything is drawn into, sized at Init. The RaylibRenderer draws into it (RaylibCanvas) and
// Present scales it to fit the window, so the game keeps its fixed-pixel layout at any window size.
RenderTexture2D g_canvas{};

// Where the canvas lands in the window: as large as fits at its own aspect ratio, centred.
Rectangle CanvasDest() {
	const auto canvas_w = static_cast<float>(g_canvas.texture.width);
	const auto canvas_h = static_cast<float>(g_canvas.texture.height);
	const auto window_w = static_cast<float>(GetScreenWidth());
	const auto window_h = static_cast<float>(GetScreenHeight());
	const float scale = std::min(window_w / canvas_w, window_h / canvas_h);
	const float w = canvas_w * scale;
	const float h = canvas_h * scale;
	return {.x = (window_w - w) / 2.0F, .y = (window_h - h) / 2.0F, .width = w, .height = h};
}

// Canvas pixels per window pixel. 1 while the window is minimized and has no size.
float CanvasPerWindowPixel() {
	const float w = CanvasDest().width;
	return w > 0.0F ? static_cast<float>(g_canvas.texture.width) / w : 1.0F;
}

// Window pixels per unit of raylib's raw mouse position. 1 on desktop. On the web, GLFW keeps scaling the mouse to
// the window size it was created with (the canvas size), so once the page resizes the window the raw position
// shrinks by canvas / window. Undo that, or clicks and hover land off target everywhere except at the canvas size.
Vector2 RawMousePerWindowPixel() {
#if defined(__EMSCRIPTEN__)
	const auto canvas_w = static_cast<float>(g_canvas.texture.width);
	const auto canvas_h = static_cast<float>(g_canvas.texture.height);
	const auto window_w = static_cast<float>(GetScreenWidth());
	const auto window_h = static_cast<float>(GetScreenHeight());
	if (canvas_w > 0.0F && canvas_h > 0.0F && window_w > 0.0F && window_h > 0.0F) {
		return {window_w / canvas_w, window_h / canvas_h};
	}
#endif
	return {1.0F, 1.0F};
}

// Keys the engine owns and the game never sees: the debug UI toggle, when the debug UI is built.
bool IsReservedKey([[maybe_unused]] const int key_code) {
#ifdef ENGINE_DEBUG_UI
	return key_code == input::kDebugUiToggleKey;
#else
	return false;
#endif
}

int KeyCodeToRay(const int key_code) {
	switch (key_code) {
	// Special keys
	case input::KeyCode::Space: return KEY_SPACE;
	case input::KeyCode::Apostrophe: return KEY_APOSTROPHE;
	case input::KeyCode::Comma: return KEY_COMMA;
	case input::KeyCode::Minus: return KEY_MINUS;
	case input::KeyCode::Period: return KEY_PERIOD;
	case input::KeyCode::Slash: return KEY_SLASH;

	// Numbers
	case input::KeyCode::Key0: return KEY_ZERO;
	case input::KeyCode::Key1: return KEY_ONE;
	case input::KeyCode::Key2: return KEY_TWO;
	case input::KeyCode::Key3: return KEY_THREE;
	case input::KeyCode::Key4: return KEY_FOUR;
	case input::KeyCode::Key5: return KEY_FIVE;
	case input::KeyCode::Key6: return KEY_SIX;
	case input::KeyCode::Key7: return KEY_SEVEN;
	case input::KeyCode::Key8: return KEY_EIGHT;
	case input::KeyCode::Key9: return KEY_NINE;

	// Symbols
	case input::KeyCode::Semicolon: return KEY_SEMICOLON;
	case input::KeyCode::Equals: return KEY_EQUAL;
	case input::KeyCode::LeftBracket: return KEY_LEFT_BRACKET;
	case input::KeyCode::Backslash: return KEY_BACKSLASH;
	case input::KeyCode::RightBracket: return KEY_RIGHT_BRACKET;
	case input::KeyCode::Grave: return KEY_GRAVE;

	// Letters
	case input::KeyCode::A: return KEY_A;
	case input::KeyCode::B: return KEY_B;
	case input::KeyCode::C: return KEY_C;
	case input::KeyCode::D: return KEY_D;
	case input::KeyCode::E: return KEY_E;
	case input::KeyCode::F: return KEY_F;
	case input::KeyCode::G: return KEY_G;
	case input::KeyCode::H: return KEY_H;
	case input::KeyCode::I: return KEY_I;
	case input::KeyCode::J: return KEY_J;
	case input::KeyCode::K: return KEY_K;
	case input::KeyCode::L: return KEY_L;
	case input::KeyCode::M: return KEY_M;
	case input::KeyCode::N: return KEY_N;
	case input::KeyCode::O: return KEY_O;
	case input::KeyCode::P: return KEY_P;
	case input::KeyCode::Q: return KEY_Q;
	case input::KeyCode::R: return KEY_R;
	case input::KeyCode::S: return KEY_S;
	case input::KeyCode::T: return KEY_T;
	case input::KeyCode::U: return KEY_U;
	case input::KeyCode::V: return KEY_V;
	case input::KeyCode::W: return KEY_W;
	case input::KeyCode::X: return KEY_X;
	case input::KeyCode::Y: return KEY_Y;
	case input::KeyCode::Z: return KEY_Z;

	// Navigation/Special keys
	case input::KeyCode::Escape: return KEY_ESCAPE;
	case input::KeyCode::Return: return KEY_ENTER;
	case input::KeyCode::Tab: return KEY_TAB;
	case input::KeyCode::Backspace: return KEY_BACKSPACE;
	case input::KeyCode::Insert: return KEY_INSERT;
	case input::KeyCode::Delete: return KEY_DELETE;

	// Arrow keys
	case input::KeyCode::Right: return KEY_RIGHT;
	case input::KeyCode::Left: return KEY_LEFT;
	case input::KeyCode::Down: return KEY_DOWN;
	case input::KeyCode::Up: return KEY_UP;

	// Navigation keys
	case input::KeyCode::PageUp: return KEY_PAGE_UP;
	case input::KeyCode::PageDown: return KEY_PAGE_DOWN;
	case input::KeyCode::Home: return KEY_HOME;
	case input::KeyCode::End: return KEY_END;

	// Lock keys
	case input::KeyCode::CapsLock: return KEY_CAPS_LOCK;
	case input::KeyCode::ScrollLock: return KEY_SCROLL_LOCK;
	case input::KeyCode::NumLock: return KEY_NUM_LOCK;
	case input::KeyCode::PrintScreen: return KEY_PRINT_SCREEN;
	case input::KeyCode::Pause: return KEY_PAUSE;

	// Function keys
	case input::KeyCode::F1: return KEY_F1;
	case input::KeyCode::F2: return KEY_F2;
	case input::KeyCode::F3: return KEY_F3;
	case input::KeyCode::F4: return KEY_F4;
	case input::KeyCode::F5: return KEY_F5;
	case input::KeyCode::F6: return KEY_F6;
	case input::KeyCode::F7: return KEY_F7;
	case input::KeyCode::F8: return KEY_F8;
	case input::KeyCode::F9: return KEY_F9;
	case input::KeyCode::F10: return KEY_F10;
	case input::KeyCode::F11: return KEY_F11;
	case input::KeyCode::F12: return KEY_F12;

	// Modifier keys
	case input::KeyCode::LeftShift: return KEY_LEFT_SHIFT;
	case input::KeyCode::LeftCtrl: return KEY_LEFT_CONTROL;
	case input::KeyCode::LeftAlt: return KEY_LEFT_ALT;
	case input::KeyCode::LeftCmd: return KEY_LEFT_SUPER;
	case input::KeyCode::RightShift: return KEY_RIGHT_SHIFT;
	case input::KeyCode::RightCtrl: return KEY_RIGHT_CONTROL;
	case input::KeyCode::RightAlt: return KEY_RIGHT_ALT;
	case input::KeyCode::RightCmd: return KEY_RIGHT_SUPER;

	// Numpad keys
	case input::KeyCode::NumPad0: return KEY_KP_0;
	case input::KeyCode::NumPad1: return KEY_KP_1;
	case input::KeyCode::NumPad2: return KEY_KP_2;
	case input::KeyCode::NumPad3: return KEY_KP_3;
	case input::KeyCode::NumPad4: return KEY_KP_4;
	case input::KeyCode::NumPad5: return KEY_KP_5;
	case input::KeyCode::NumPad6: return KEY_KP_6;
	case input::KeyCode::NumPad7: return KEY_KP_7;
	case input::KeyCode::NumPad8: return KEY_KP_8;
	case input::KeyCode::NumPad9: return KEY_KP_9;
	case input::KeyCode::NumPadDecimal: return KEY_KP_DECIMAL;
	case input::KeyCode::NumPadDivide: return KEY_KP_DIVIDE;
	case input::KeyCode::NumPadMultiply: return KEY_KP_MULTIPLY;
	case input::KeyCode::NumPadSubtract: return KEY_KP_SUBTRACT;
	case input::KeyCode::NumPadAdd: return KEY_KP_ADD;
	case input::KeyCode::NumPadEnter: return KEY_KP_ENTER;

	default: return 0;
	}
}

// Passes the game's lock request on to raylib when it changes. A browser can refuse the lock or drop it later (Esc), so
// a lock that is wanted but not held is asked for again on a mouse press, the gesture the browser needs, unless the
// press is on a debug panel. On desktop the lock holds once asked for. Leaves raylib's mouse offset and scale at none.
void ApplyCursorLock(const bool wanted, const bool press_on_debug_ui) {
	const bool held = IsCursorHidden();
	const bool pressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
	const bool ask_again = wanted && !held && pressed && !press_on_debug_ui;
	if (wanted == g_cursor_lock_asked && !ask_again) {
		return;
	}
	g_cursor_lock_asked = wanted;

	// With no offset or scale, raylib reports the position in the units SetMousePosition takes.
	SetMouseOffset(0, 0);
	SetMouseScale(1.0F, 1.0F);
	const Vector2 position = GetMousePosition();
	if (wanted) {
		DisableCursor();
	}
	else {
		EnableCursor();
	}
	// raylib moved the mouse to the window's center. Put it back when the lock wasn't held, or this press and every one
	// until the mouse next moves would land there, whether or not the browser grants the lock.
	if (!held) {
		SetMousePosition(static_cast<int>(position.x), static_cast<int>(position.y));
	}
}

// The printable characters of `chars`, plus newline and tab.
std::string PrintableText(const std::vector<int>& chars) {
	std::string text;
	for (const int ch : chars) {
		if ((ch >= 32 && ch <= 126) || ch == '\n' || ch == '\t') {
			text += static_cast<char>(ch);
		}
	}
	return text;
}

// This Frame's input as raylib reports it. `chars` is the typed characters, already drained from raylib's queue.
input::InputSample SampleInput(const std::vector<int>& chars) {
	input::InputSample sample;
	for (const auto& [name, code] : input::KeyNames()) {
		if (IsReservedKey(code)) {
			continue;
		}
		const int key = KeyCodeToRay(code);
		const auto index = static_cast<std::size_t>(code);
		sample.keys_down[index] = IsKeyDown(key);
		sample.key_presses[index] = IsKeyPressed(key) || IsKeyPressedRepeat(key);
	}
	sample.left_down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
	sample.right_down = IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
	sample.middle_down = IsMouseButtonDown(MOUSE_BUTTON_MIDDLE);

	const Vector2 position = GetMousePosition();
	sample.position = {.x = position.x, .y = position.y};
	// raylib's mouse scale doesn't reach the delta. Undoing the web's GLFW mouse scaling gives window pixels, the same
	// at any window size; the Canvas scale on top of that gives Canvas pixels.
	const Vector2 delta = GetMouseDelta();
	const Vector2 raw = RawMousePerWindowPixel();
	const float to_canvas = CanvasPerWindowPixel();
	sample.raw_delta = {.x = delta.x * raw.x, .y = delta.y * raw.y};
	sample.delta = {.x = sample.raw_delta.x * to_canvas, .y = sample.raw_delta.y * to_canvas};
	const Vector2 wheel = GetMouseWheelMoveV();
	sample.wheel = {.x = wheel.x, .y = wheel.y};

	sample.text = PrintableText(chars);
	sample.cursor_locked = IsCursorHidden(); // asks raylib: the browser drops the pointer lock on Esc
	return sample;
}

std::string AssetDirectoryPath() {
#if defined(__EMSCRIPTEN__)
	return "/assets";
#else
	return std::string(GetApplicationDirectory()) + "assets";
#endif
}

// raylib clears the request each time it polls, so it reads true for one Frame. A browser page has no close button of
// its own, and raylib's web version of this call would sleep.
bool CloseRequestedSinceLastPoll() {
#if defined(__EMSCRIPTEN__)
	return false;
#else
	return WindowShouldClose();
#endif
}

} // namespace

const RenderTexture2D& RaylibCanvas() { return g_canvas; }

RaylibWindow::RaylibWindow() : Window(AssetDirectoryPath()) {}

RaylibWindow::~RaylibWindow() {
	if (!IsWindowReady()) {
		return; // Init never ran
	}
	UnloadRenderTexture(g_canvas);
	g_canvas = {};
	CloseWindow();
}

void RaylibWindow::Init(const int width, const int height, const std::string_view title) {
	Window::Init(width, height, title);
	SetConfigFlags(FLAG_WINDOW_RESIZABLE);
	InitWindow(width, height, std::string(title).c_str());
	g_canvas = LoadRenderTexture(width, height);
	SetTextureFilter(g_canvas.texture, TEXTURE_FILTER_BILINEAR);
	SetExitKey(KEY_NULL); // we use Esc for pause, not window-close
	SetFrameRate({});
}

void RaylibWindow::SetFullscreen(const bool fullscreen) {
#if defined(__EMSCRIPTEN__)
	// Straight to the browser: raylib's ToggleFullscreen needs a Module method the build doesn't export. A request made
	// outside a click or key (a saved setting, at load) waits for the next one, and leaving cancels one still waiting.
	if (fullscreen) {
		emscripten_request_fullscreen("#canvas", EM_TRUE);
	}
	else {
		emscripten_exit_fullscreen();
	}
#else
	if (fullscreen != IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE)) {
		ToggleBorderlessWindowed();
	}
#endif
}

void RaylibWindow::SetFrameRate(const FrameRate& rate) {
#if !defined(__EMSCRIPTEN__)
	// A browser's animation frame always paces the page, so there is no swap interval to set.
	if (rate.mode == FrameRateMode::VSync) {
		SetWindowState(FLAG_VSYNC_HINT);
	}
	else {
		ClearWindowState(FLAG_VSYNC_HINT);
	}
#endif
	// A target of 0 leaves the Frame unthrottled: vsync paces it, or nothing does.
	SetTargetFPS(rate.mode == FrameRateMode::Capped ? rate.cap : 0);
}

WindowPoll RaylibWindow::Poll(const input::CursorLock& cursor_lock, platform::DebugUi& debug_ui) {
	profiling::Zone _zone{"Window::Poll"};
	ApplyCursorLock(cursor_lock.wanted, debug_ui.CapturesMouse());

	// Map the mouse from window pixels to canvas pixels, for the game and the debug UI alike. raylib computes
	// (raw + offset) * scale, so the web correction folds into both terms.
	const Rectangle dest = CanvasDest();
	const float to_canvas = CanvasPerWindowPixel();
	const Vector2 raw = RawMousePerWindowPixel();
	SetMouseOffset(static_cast<int>(-dest.x / raw.x), static_cast<int>(-dest.y / raw.y));
	SetMouseScale(to_canvas * raw.x, to_canvas * raw.y);

	BeginDrawing(); // starts raylib's frame timing; the Renderer draws into the Canvas before Present

	// Drained once, so the debug UI and the game both see them.
	std::vector<int> chars;
	for (int ch = GetCharPressed(); ch != 0; ch = GetCharPressed()) {
		chars.push_back(ch);
	}

#ifdef ENGINE_DEBUG_UI
	// The toggle key is reserved (see SampleInput); it is ignored while typing into an ImGui field, and the toggle
	// frame's typed characters are dropped so it never lands in a text field.
	if (!debug_ui.CapturesKeyboard() && IsKeyPressed(KeyCodeToRay(input::kDebugUiToggleKey))) {
		debug_ui.SetVisible(!debug_ui.IsVisible());
		chars.clear();
	}
	if (debug_ui.IsVisible()) {
		platform::rlimgui::QueueInput(chars);
	}
#endif
	return {
		.state = {.width = GetScreenWidth(), .height = GetScreenHeight(), .focused = IsWindowFocused()},
		.clock = {.dt = GetFrameTime(), .time = GetTime(), .fps = GetFPS()},
		.input = SampleInput(chars),
		.close_requested = CloseRequestedSinceLastPoll(),
	};
}

void RaylibWindow::Present() {
	profiling::Zone _zone{"Window::Present"}; // includes GPU present/vsync wait
	ClearBackground(BLACK);
	// Render textures are stored bottom-up, so the negative source height flips the canvas upright. Blending is off
	// for the copy: translucent draws leave the canvas alpha below 1, which would otherwise darken it against black.
	const auto canvas_w = static_cast<float>(g_canvas.texture.width);
	const auto canvas_h = static_cast<float>(g_canvas.texture.height);
	rlDrawRenderBatchActive();
	rlDisableColorBlend();
	DrawTexturePro(
		g_canvas.texture,
		{.x = 0.0F, .y = 0.0F, .width = canvas_w, .height = -canvas_h},
		CanvasDest(),
		{},
		0.0F,
		WHITE
	);
	rlDrawRenderBatchActive();
	rlEnableColorBlend();
	EndDrawing();
}

} // namespace engine::window
