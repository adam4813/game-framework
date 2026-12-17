#pragma once

#include <bitset>
#include <string>

#include "engine/input/input.hpp"
#include "engine/window/canvas_fit.hpp"

union SDL_Event;

namespace engine::window {

// SDL's events as the InputSample a Frame reads: the SdlWindow hands it every event its poll takes, then asks for the
// sample. Keys are read by their place on the keyboard (SDL scancodes), as raylib's were, so WASD stays under the left
// hand on any layout. Held keys and buttons carry over from Frame to Frame; presses, motion, wheel and text last one
// Frame. Typed text keeps printable ASCII only, as raylib's did. Mouse positions are in SDL's window coordinates until
// Sample maps them to the Canvas.
class SdlInput {
public:
	// Starts a Frame: clears what lasts one Frame and keeps what is held.
	void BeginFrame();
	// Takes one event; ignores those that aren't input. Losing the window's focus lets go of every key and button, since
	// their releases go to another window.
	void Handle(const SDL_Event& event);
	// This Frame's input so far, the mouse in Canvas pixels through `fit`, which is made in the window's pixels: SDL's
	// window coordinates times `pixel_density` (SDL_GetWindowPixelDensity), larger than 1 on a high-density display.
	// `raw_delta` is in window pixels. Leaves `cursor_locked` false: the window knows that, not the events.
	[[nodiscard]] input::InputSample Sample(const CanvasFit& fit, float pixel_density = 1.0F) const;

private:
	std::bitset<input::InputState::MaxKeys> keysDown_;
	std::bitset<input::InputState::MaxKeys> keyPresses_;
	bool leftDown_{false};
	bool rightDown_{false};
	bool middleDown_{false};
	input::MouseCoord position_; // window coordinates
	input::MouseCoord motion_;   // window coordinates, this Frame
	input::MouseCoord wheel_;
	std::string text_;
};

} // namespace engine::window
