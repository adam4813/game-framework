#include "sdl_input.hpp"

#include <SDL3/SDL.h>

namespace engine::window {

namespace {

namespace KeyCode = input::KeyCode;

struct KeyMapping {
	SDL_Scancode scancode;
	int key;
};

// clang-format off
constexpr KeyMapping kKeys[] = {
	{SDL_SCANCODE_A, KeyCode::A}, {SDL_SCANCODE_B, KeyCode::B}, {SDL_SCANCODE_C, KeyCode::C},
	{SDL_SCANCODE_D, KeyCode::D}, {SDL_SCANCODE_E, KeyCode::E}, {SDL_SCANCODE_F, KeyCode::F},
	{SDL_SCANCODE_G, KeyCode::G}, {SDL_SCANCODE_H, KeyCode::H}, {SDL_SCANCODE_I, KeyCode::I},
	{SDL_SCANCODE_J, KeyCode::J}, {SDL_SCANCODE_K, KeyCode::K}, {SDL_SCANCODE_L, KeyCode::L},
	{SDL_SCANCODE_M, KeyCode::M}, {SDL_SCANCODE_N, KeyCode::N}, {SDL_SCANCODE_O, KeyCode::O},
	{SDL_SCANCODE_P, KeyCode::P}, {SDL_SCANCODE_Q, KeyCode::Q}, {SDL_SCANCODE_R, KeyCode::R},
	{SDL_SCANCODE_S, KeyCode::S}, {SDL_SCANCODE_T, KeyCode::T}, {SDL_SCANCODE_U, KeyCode::U},
	{SDL_SCANCODE_V, KeyCode::V}, {SDL_SCANCODE_W, KeyCode::W}, {SDL_SCANCODE_X, KeyCode::X},
	{SDL_SCANCODE_Y, KeyCode::Y}, {SDL_SCANCODE_Z, KeyCode::Z},
	{SDL_SCANCODE_0, KeyCode::Key0}, {SDL_SCANCODE_1, KeyCode::Key1}, {SDL_SCANCODE_2, KeyCode::Key2},
	{SDL_SCANCODE_3, KeyCode::Key3}, {SDL_SCANCODE_4, KeyCode::Key4}, {SDL_SCANCODE_5, KeyCode::Key5},
	{SDL_SCANCODE_6, KeyCode::Key6}, {SDL_SCANCODE_7, KeyCode::Key7}, {SDL_SCANCODE_8, KeyCode::Key8},
	{SDL_SCANCODE_9, KeyCode::Key9},
	{SDL_SCANCODE_RETURN, KeyCode::Return}, {SDL_SCANCODE_ESCAPE, KeyCode::Escape},
	{SDL_SCANCODE_BACKSPACE, KeyCode::Backspace}, {SDL_SCANCODE_TAB, KeyCode::Tab},
	{SDL_SCANCODE_SPACE, KeyCode::Space}, {SDL_SCANCODE_DELETE, KeyCode::Delete},
	{SDL_SCANCODE_MINUS, KeyCode::Minus}, {SDL_SCANCODE_EQUALS, KeyCode::Equals},
	{SDL_SCANCODE_LEFTBRACKET, KeyCode::LeftBracket}, {SDL_SCANCODE_RIGHTBRACKET, KeyCode::RightBracket},
	{SDL_SCANCODE_BACKSLASH, KeyCode::Backslash}, {SDL_SCANCODE_SEMICOLON, KeyCode::Semicolon},
	{SDL_SCANCODE_APOSTROPHE, KeyCode::Apostrophe}, {SDL_SCANCODE_COMMA, KeyCode::Comma},
	{SDL_SCANCODE_PERIOD, KeyCode::Period}, {SDL_SCANCODE_SLASH, KeyCode::Slash},
	{SDL_SCANCODE_GRAVE, KeyCode::Grave},
	{SDL_SCANCODE_RIGHT, KeyCode::Right}, {SDL_SCANCODE_LEFT, KeyCode::Left},
	{SDL_SCANCODE_DOWN, KeyCode::Down}, {SDL_SCANCODE_UP, KeyCode::Up},
	{SDL_SCANCODE_HOME, KeyCode::Home}, {SDL_SCANCODE_END, KeyCode::End},
	{SDL_SCANCODE_PAGEUP, KeyCode::PageUp}, {SDL_SCANCODE_PAGEDOWN, KeyCode::PageDown},
	{SDL_SCANCODE_INSERT, KeyCode::Insert},
	{SDL_SCANCODE_F1, KeyCode::F1}, {SDL_SCANCODE_F2, KeyCode::F2}, {SDL_SCANCODE_F3, KeyCode::F3},
	{SDL_SCANCODE_F4, KeyCode::F4}, {SDL_SCANCODE_F5, KeyCode::F5}, {SDL_SCANCODE_F6, KeyCode::F6},
	{SDL_SCANCODE_F7, KeyCode::F7}, {SDL_SCANCODE_F8, KeyCode::F8}, {SDL_SCANCODE_F9, KeyCode::F9},
	{SDL_SCANCODE_F10, KeyCode::F10}, {SDL_SCANCODE_F11, KeyCode::F11}, {SDL_SCANCODE_F12, KeyCode::F12},
	{SDL_SCANCODE_KP_0, KeyCode::NumPad0}, {SDL_SCANCODE_KP_1, KeyCode::NumPad1},
	{SDL_SCANCODE_KP_2, KeyCode::NumPad2}, {SDL_SCANCODE_KP_3, KeyCode::NumPad3},
	{SDL_SCANCODE_KP_4, KeyCode::NumPad4}, {SDL_SCANCODE_KP_5, KeyCode::NumPad5},
	{SDL_SCANCODE_KP_6, KeyCode::NumPad6}, {SDL_SCANCODE_KP_7, KeyCode::NumPad7},
	{SDL_SCANCODE_KP_8, KeyCode::NumPad8}, {SDL_SCANCODE_KP_9, KeyCode::NumPad9},
	{SDL_SCANCODE_KP_MULTIPLY, KeyCode::NumPadMultiply}, {SDL_SCANCODE_KP_PLUS, KeyCode::NumPadAdd},
	{SDL_SCANCODE_KP_MINUS, KeyCode::NumPadSubtract}, {SDL_SCANCODE_KP_PERIOD, KeyCode::NumPadDecimal},
	{SDL_SCANCODE_KP_DIVIDE, KeyCode::NumPadDivide}, {SDL_SCANCODE_KP_ENTER, KeyCode::NumPadEnter},
	{SDL_SCANCODE_LCTRL, KeyCode::LeftCtrl}, {SDL_SCANCODE_LSHIFT, KeyCode::LeftShift},
	{SDL_SCANCODE_LALT, KeyCode::LeftAlt}, {SDL_SCANCODE_LGUI, KeyCode::LeftCmd},
	{SDL_SCANCODE_RCTRL, KeyCode::RightCtrl}, {SDL_SCANCODE_RSHIFT, KeyCode::RightShift},
	{SDL_SCANCODE_RALT, KeyCode::RightAlt}, {SDL_SCANCODE_RGUI, KeyCode::RightCmd},
	{SDL_SCANCODE_CAPSLOCK, KeyCode::CapsLock}, {SDL_SCANCODE_NUMLOCKCLEAR, KeyCode::NumLock},
	{SDL_SCANCODE_SCROLLLOCK, KeyCode::ScrollLock}, {SDL_SCANCODE_PRINTSCREEN, KeyCode::PrintScreen},
	{SDL_SCANCODE_PAUSE, KeyCode::Pause},
};
// clang-format on

// The KeyCode at `scancode`'s place, or Unknown for a key the engine doesn't name.
int KeyCodeAt(const SDL_Scancode scancode) {
	for (const auto& [from, key] : kKeys) {
		if (from == scancode) {
			return key;
		}
	}
	return KeyCode::Unknown;
}

} // namespace

void SdlInput::BeginFrame() {
	keyPresses_.reset();
	motion_ = {};
	wheel_ = {};
	text_.clear();
}

void SdlInput::Handle(const SDL_Event& event) {
	switch (event.type) {
	case SDL_EVENT_KEY_DOWN:
	case SDL_EVENT_KEY_UP:
	{
		const int key = KeyCodeAt(event.key.scancode);
		if (key == KeyCode::Unknown) {
			return;
		}
		const auto index = static_cast<std::size_t>(key);
		keysDown_[index] = event.key.down;
		if (event.key.down) {
			keyPresses_[index] = true; // a first press or an auto-repeat
		}
		return;
	}
	case SDL_EVENT_TEXT_INPUT:
		for (const char* ch = event.text.text; ch != nullptr && *ch != '\0'; ++ch) {
			if (*ch >= ' ' && *ch <= '~') {
				text_ += *ch;
			}
		}
		return;
	case SDL_EVENT_MOUSE_BUTTON_DOWN:
	case SDL_EVENT_MOUSE_BUTTON_UP:
		switch (event.button.button) {
		case SDL_BUTTON_LEFT: leftDown_ = event.button.down; break;
		case SDL_BUTTON_RIGHT: rightDown_ = event.button.down; break;
		case SDL_BUTTON_MIDDLE: middleDown_ = event.button.down; break;
		default: break;
		}
		return;
	case SDL_EVENT_MOUSE_MOTION:
		position_ = {.x = event.motion.x, .y = event.motion.y};
		motion_.x += event.motion.xrel;
		motion_.y += event.motion.yrel;
		return;
	case SDL_EVENT_MOUSE_WHEEL:
	{
		// A flipped wheel (natural scrolling) reports the other way round; the game wants the direction scrolled.
		const float sign = event.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1.0F : 1.0F;
		wheel_.x += event.wheel.x * sign;
		wheel_.y += event.wheel.y * sign;
		return;
	}
	case SDL_EVENT_WINDOW_FOCUS_LOST:
		keysDown_.reset();
		leftDown_ = false;
		rightDown_ = false;
		middleDown_ = false;
		return;
	default: return;
	}
}

input::InputSample SdlInput::Sample(const CanvasFit& fit, const float pixel_density) const {
	input::InputSample sample;
	sample.keys_down = keysDown_;
	sample.key_presses = keyPresses_;
	sample.left_down = leftDown_;
	sample.right_down = rightDown_;
	sample.middle_down = middleDown_;
	const glm::vec2 position = fit.ToCanvas(glm::vec2{position_.x, position_.y} * pixel_density);
	sample.position = {.x = position.x, .y = position.y};
	sample.raw_delta = {.x = motion_.x * pixel_density, .y = motion_.y * pixel_density};
	sample.delta = {.x = sample.raw_delta.x / fit.scale, .y = sample.raw_delta.y / fit.scale};
	sample.wheel = wheel_;
	sample.text = text_;
	return sample;
}

} // namespace engine::window
