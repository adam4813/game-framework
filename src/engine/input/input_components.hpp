#pragma once

#include <array>
#include <bitset>
#include <string>

namespace engine::input {

// Key state tracking (similar to flecs-components-input)
struct KeyState {
	bool pressed{false}; // Key was pressed this frame (rising edge)
	bool state{false};   // Current key state (down/up)
	bool current{false}; // Current frame state
	bool repeat{false};  // Pressed this frame OR an OS auto-repeat fired while held (for text editing)
};

// Mouse coordinate tracking
struct MouseCoord {
	float x{0.0F};
	float y{0.0F};
};

// Mouse state including all tracked coordinates
struct MouseState {
	KeyState left;              // Left button state
	KeyState right;             // Right button state
	KeyState middle;            // Middle button state
	MouseCoord window_position; // Canvas pixels
	MouseCoord relative;        // Canvas-pixel movement this frame
	MouseCoord raw_relative;    // Window-pixel movement, no canvas scale (look)
	MouseCoord view;            // View-space coordinates
	MouseCoord scroll;          // Scroll wheel delta
};

// Main input singleton - filled by InputPoll from the InputSample
// Represents the complete input state for the current frame
struct InputState {
	static constexpr size_t MaxKeys = 1600;
	std::array<KeyState, MaxKeys> keys;
	MouseState mouse;

	// === Script-facing helpers ===
	// key is a KeyCode constant (see the KeyCode namespace below).

	// True while the key is held down.
	[[nodiscard]] bool IsKeyDown(const int key) const {
		return key >= 0 && key < static_cast<int>(MaxKeys) && keys[static_cast<size_t>(key)].state;
	}

	// True only on the frame the key transitioned to pressed (rising edge).
	[[nodiscard]] bool WasKeyPressed(const int key) const {
		return key >= 0 && key < static_cast<int>(MaxKeys) && keys[static_cast<size_t>(key)].pressed;
	}

	// True on the initial press and on each OS auto-repeat while held (for held-to-repeat editing).
	[[nodiscard]] bool WasKeyPressedOrRepeated(const int key) const {
		return key >= 0 && key < static_cast<int>(MaxKeys) && keys[static_cast<size_t>(key)].repeat;
	}

	// True while the key is not held down.
	[[nodiscard]] bool IsKeyUp(const int key) const { return !IsKeyDown(key); }
};

// Singleton: this Frame's input as the window read it, before any gate or edge detection. The window's poll
// (window::PollWindow) fills it at the start of each Frame, and InputPoll copies it into InputState and RawInput. The
// UI and gameplay read keys and the mouse from those, and only `cursor_locked` from here. A headless world has no
// window, so its sample stays empty unless a test or tool writes one.
struct InputSample {
	std::bitset<InputState::MaxKeys> keys_down;   // by KeyCode
	std::bitset<InputState::MaxKeys> key_presses; // went down this Frame, or an OS auto-repeat fired while held
	bool left_down{false};
	bool right_down{false};
	bool middle_down{false};
	MouseCoord position;  // Canvas pixels
	MouseCoord delta;     // movement this Frame, in Canvas pixels
	MouseCoord raw_delta; // the same movement in window pixels, so it doesn't depend on the Canvas scale
	MouseCoord wheel;
	std::string text; // printable text typed this Frame
	// Whether the window holds the cursor lock now. It can differ from CursorLock::wanted: a browser grants the lock
	// only on a user gesture, and drops it on Esc.
	bool cursor_locked{false};
};

// Singleton: the game's request for the cursor lock (mouselook): the cursor hidden, with unbounded relative motion.
// The window applies it at its next poll and reports the result in InputSample::cursor_locked. While `wanted` stays
// true, a lock the browser dropped or refused is asked for again on the next mouse press off the debug UI; a game that
// opens a menu when the lock goes sets it to false.
struct CursorLock {
	bool wanted{false};
};

// Printable text typed this frame (UTF-8, in order), copied from the InputSample by InputPoll and cleared each frame by
// InputResetFrameState. Kept in its own singleton — not as an InputState member — because InputState is exposed to
// scripts as a by-value POD type (scripts do `InputState input = GetInputState();`), which requires it to stay trivially
// copyable; a std::string member would break that. The UI's text fields read RawInput::text instead.
struct TypedText {
	std::string text;
};

// Singleton: which input the debug UI claimed this Frame (the pointer over a panel, a text field active). The debug
// module writes it before InputPoll, which withholds the same input from the game. The mouse position still flows.
struct DebugUiCapture {
	bool mouse{false};
	bool keyboard{false};
};

// Singleton: which input the UI claimed on its last interaction pass, so gameplay doesn't also act on it. The
// UI fills it (UICapture pass, after its interaction systems); InputPoll honors it the way it honors the debug UI's
// capture, one Frame later (the UI pass runs after InputPoll).
//   pointer  - the cursor is over an interactive element, a captured press is held, or a Modal is open. InputPoll
//              reports the mouse buttons up with zero delta and scroll; the position still flows.
//   keyboard - a focused text field (UIFocus) wants the keyboard. InputPoll reports every key up, no repeats and no
//              typed text to gameplay. The field itself edits from RawInput's keys and text, which this gate doesn't hide.
// A locked cursor skips the pointer gate, as it does for the debug UI.
struct UICapture {
	bool pointer{false};
	bool keyboard{false};
	// InputPoll's own state, not the UI's: a button went down while `pointer` was set and hasn't been released, so
	// the press/drag stays captured even once the cursor leaves the element.
	bool pointer_latched{false};
};

// Singleton: the mouse, keys and typed text as the InputSample reported them, before UICapture gates them (the debug
// UI's gate still applies). InputPoll writes it every Frame beside InputState. The UI reads its clicks, drags, wheel,
// editing keys and typed text from here, since captured input is hidden from InputState (and the UI is what captured
// it). Gameplay reads InputState. A std::string member is fine: unlike InputState this isn't exposed to scripts.
struct RawInput {
	std::array<KeyState, InputState::MaxKeys> keys;
	MouseState mouse;
	std::string text; // printable text typed this Frame (UTF-8); cleared by InputResetFrameState

	[[nodiscard]] bool WasKeyPressed(const int key) const {
		return key >= 0 && key < static_cast<int>(InputState::MaxKeys) && keys[static_cast<size_t>(key)].pressed;
	}
	// True on the initial press and on each OS auto-repeat while held.
	[[nodiscard]] bool WasKeyPressedOrRepeated(const int key) const {
		return key >= 0 && key < static_cast<int>(InputState::MaxKeys) && keys[static_cast<size_t>(key)].repeat;
	}
};

// Keys held down from outside the window: `held` is a space-separated list of KeyCode constant names
// (see key_names.hpp), e.g. "D LeftShift". InputPoll treats each as physically held, with the usual
// rising-edge `pressed` on the first frame. Reflected so the Remote API can press keys
// (`flecs-api.js press-keys`); an unknown name is logged and ignored. Empty means no override.
struct KeyOverride {
	std::string held;
};

// === TAG COMPONENTS ===
// Used to filter systems to run only when input is available
struct InputEnabled {};

// === KEY CODE CONSTANTS ===
// US keyboard layout key codes and modifiers
namespace KeyCode {
// Special keys
constexpr int Unknown = 0;
constexpr int Return = '\r';
constexpr int Escape = 0x001B;
constexpr int Backspace = '\b';
constexpr int Tab = '\t';
constexpr int Space = ' ';
constexpr int Delete = 127;

// Numbers (top row)
constexpr int Key0 = '0';
constexpr int Key1 = '1';
constexpr int Key2 = '2';
constexpr int Key3 = '3';
constexpr int Key4 = '4';
constexpr int Key5 = '5';
constexpr int Key6 = '6';
constexpr int Key7 = '7';
constexpr int Key8 = '8';
constexpr int Key9 = '9';

// Letter keys (lowercase)
constexpr int A = 'a';
constexpr int B = 'b';
constexpr int C = 'c';
constexpr int D = 'd';
constexpr int E = 'e';
constexpr int F = 'f';
constexpr int G = 'g';
constexpr int H = 'h';
constexpr int I = 'i';
constexpr int J = 'j';
constexpr int K = 'k';
constexpr int L = 'l';
constexpr int M = 'm';
constexpr int N = 'n';
constexpr int O = 'o';
constexpr int P = 'p';
constexpr int Q = 'q';
constexpr int R = 'r';
constexpr int S = 's';
constexpr int T = 't';
constexpr int U = 'u';
constexpr int V = 'v';
constexpr int W = 'w';
constexpr int X = 'x';
constexpr int Y = 'y';
constexpr int Z = 'z';

// Symbol keys
constexpr int Minus = '-';        // - and _
constexpr int Equals = '=';       // = and +
constexpr int LeftBracket = '[';  // [ and {
constexpr int RightBracket = ']'; // ] and }
constexpr int Backslash = '\\';   // \ and |
constexpr int Semicolon = ';';    // ; and :
constexpr int Apostrophe = '\'';  // ' and "
constexpr int Comma = ',';        // , and <
constexpr int Period = '.';       // . and >
constexpr int Slash = '/';        // / and ?
constexpr int Grave = '`';        // ` and ~

// Arrow keys
constexpr int Right = 0x0104;
constexpr int Left = 0x0105;
constexpr int Down = 0x0106;
constexpr int Up = 0x0107;

// Navigation keys
constexpr int Home = 0x0108;
constexpr int End = 0x0109;
constexpr int PageUp = 0x010A;
constexpr int PageDown = 0x010B;
constexpr int Insert = 0x010C;

// Function keys
constexpr int F1 = 0x0201;
constexpr int F2 = 0x0202;
constexpr int F3 = 0x0203;
constexpr int F4 = 0x0204;
constexpr int F5 = 0x0205;
constexpr int F6 = 0x0206;
constexpr int F7 = 0x0207;
constexpr int F8 = 0x0208;
constexpr int F9 = 0x0209;
constexpr int F10 = 0x020A;
constexpr int F11 = 0x020B;
constexpr int F12 = 0x020C;

// Numpad keys
constexpr int NumPad0 = 0x0300;
constexpr int NumPad1 = 0x0301;
constexpr int NumPad2 = 0x0302;
constexpr int NumPad3 = 0x0303;
constexpr int NumPad4 = 0x0304;
constexpr int NumPad5 = 0x0305;
constexpr int NumPad6 = 0x0306;
constexpr int NumPad7 = 0x0307;
constexpr int NumPad8 = 0x0308;
constexpr int NumPad9 = 0x0309;
constexpr int NumPadMultiply = 0x030A;
constexpr int NumPadAdd = 0x030B;
constexpr int NumPadSubtract = 0x030C;
constexpr int NumPadDecimal = 0x030D;
constexpr int NumPadDivide = 0x030E;
constexpr int NumPadEnter = 0x030F;

// Modifier keys
constexpr int LeftCtrl = 0x0401;
constexpr int LeftShift = 0x0402;
constexpr int LeftAlt = 0x0403;
constexpr int LeftCmd = 0x0404;

constexpr int RightCtrl = 0x0405;
constexpr int RightShift = 0x0406;
constexpr int RightAlt = 0x0407;
constexpr int RightCmd = 0x0408;

// Lock keys
constexpr int CapsLock = 0x0501;
constexpr int NumLock = 0x0502;
constexpr int ScrollLock = 0x0503;

// Media/System keys (optional extended support)
constexpr int PrintScreen = 0x0601;
constexpr int Pause = 0x0602;
} // namespace KeyCode

/// Engine-wide key that toggles debug rendering overlays (physics wireframes, nav paths, etc.)
inline constexpr int kDebugRenderKey = KeyCode::F3;

/// Engine-wide key that shows/hides the ImGui debug UI (debug::IDebugUiBackend).
inline constexpr int kDebugUiToggleKey = KeyCode::Grave;

} // namespace engine::input
