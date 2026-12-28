// The WebGPU build's window (ENGINE_RENDERER=webgpu only): SDL's events as the InputSample a Frame reads. The events are
// built by hand, so no SDL window is opened.

#include <set>
#include <string>

#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#include "engine/input/input.hpp"
#include "engine/window/sdl/sdl_input.hpp"
#include "engine/window/window.hpp"

using engine::input::InputSample;
using engine::window::Canvas;
using engine::window::FitCanvas;
using engine::window::SdlInput;
namespace KeyCode = engine::input::KeyCode;

namespace {

// A 1280 by 720 Canvas in a window of the same size: window and Canvas coordinates agree.
const auto kSameSize = FitCanvas(Canvas{.width = 1280, .height = 720}, 1280, 720);

SDL_Event Key(const SDL_EventType type, const SDL_Scancode scancode, const bool repeat = false) {
	SDL_Event event{};
	event.type = type;
	event.key.scancode = scancode;
	event.key.down = type == SDL_EVENT_KEY_DOWN;
	event.key.repeat = repeat;
	return event;
}

SDL_Event Button(const SDL_EventType type, const Uint8 button) {
	SDL_Event event{};
	event.type = type;
	event.button.button = button;
	event.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
	return event;
}

SDL_Event Motion(const float x, const float y, const float dx, const float dy) {
	SDL_Event event{};
	event.type = SDL_EVENT_MOUSE_MOTION;
	event.motion.x = x;
	event.motion.y = y;
	event.motion.xrel = dx;
	event.motion.yrel = dy;
	return event;
}

SDL_Event Text(const char* text) {
	SDL_Event event{};
	event.type = SDL_EVENT_TEXT_INPUT;
	event.text.text = text;
	return event;
}

bool Down(const InputSample& sample, const int key) { return sample.keys_down[static_cast<size_t>(key)]; }
bool Pressed(const InputSample& sample, const int key) { return sample.key_presses[static_cast<size_t>(key)]; }

// ── Keys ──

TEST(SdlInput, a_pressed_key_is_down_and_pressed_then_only_held) {
	SdlInput input;
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_W));
	const auto first = input.Sample(kSameSize);

	input.BeginFrame();
	const auto second = input.Sample(kSameSize);

	EXPECT_TRUE(Down(first, KeyCode::W));
	EXPECT_TRUE(Pressed(first, KeyCode::W));
	EXPECT_TRUE(Down(second, KeyCode::W));
	EXPECT_FALSE(Pressed(second, KeyCode::W));
}

TEST(SdlInput, an_auto_repeat_counts_as_a_press) {
	SdlInput input;
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_BACKSPACE));
	input.BeginFrame();

	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_BACKSPACE, true));

	EXPECT_TRUE(Pressed(input.Sample(kSameSize), KeyCode::Backspace));
}

TEST(SdlInput, a_tap_within_one_frame_is_pressed_but_not_held) {
	SdlInput input;
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_SPACE));
	input.Handle(Key(SDL_EVENT_KEY_UP, SDL_SCANCODE_SPACE));

	const auto sample = input.Sample(kSameSize);

	EXPECT_TRUE(Pressed(sample, KeyCode::Space));
	EXPECT_FALSE(Down(sample, KeyCode::Space));
}

TEST(SdlInput, keys_are_read_by_position_on_the_keyboard) {
	SdlInput input;
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_LSHIFT));
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_UP));
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_KP_ENTER));
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_F12));

	const auto sample = input.Sample(kSameSize);

	EXPECT_TRUE(Down(sample, KeyCode::LeftShift));
	EXPECT_TRUE(Down(sample, KeyCode::Up));
	EXPECT_TRUE(Down(sample, KeyCode::NumPadEnter));
	EXPECT_TRUE(Down(sample, KeyCode::F12));
	EXPECT_FALSE(Down(sample, KeyCode::Return));
}

TEST(SdlInput, every_key_the_engine_names_can_be_pressed) {
	std::set<int> reachable;
	for (int scancode = 0; scancode < SDL_SCANCODE_COUNT; ++scancode) {
		SdlInput input;
		input.Handle(Key(SDL_EVENT_KEY_DOWN, static_cast<SDL_Scancode>(scancode)));
		const auto sample = input.Sample(kSameSize);
		for (const auto& [name, code] : engine::input::KeyNames()) {
			if (Down(sample, code)) {
				reachable.insert(code);
			}
		}
	}

	for (const auto& [name, code] : engine::input::KeyNames()) {
		EXPECT_TRUE(reachable.contains(code)) << name;
	}
}

TEST(SdlInput, losing_focus_lets_go_of_every_key_and_button) {
	SdlInput input;
	input.Handle(Key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_A));
	input.Handle(Button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT));
	SDL_Event focus_lost{};
	focus_lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;

	input.Handle(focus_lost);
	const auto sample = input.Sample(kSameSize);

	EXPECT_FALSE(Down(sample, KeyCode::A));
	EXPECT_FALSE(sample.left_down);
}

// ── Text ──

TEST(SdlInput, typed_text_arrives_in_order_for_one_frame) {
	SdlInput input;
	input.Handle(Text("ab"));
	input.Handle(Text("c"));
	const auto first = input.Sample(kSameSize);

	input.BeginFrame();

	EXPECT_EQ(first.text, "abc");
	EXPECT_EQ(input.Sample(kSameSize).text, "");
}

TEST(SdlInput, typed_text_keeps_printable_ascii_only) {
	SdlInput input;
	input.Handle(Text("caf\xC3\xA9!"));

	EXPECT_EQ(input.Sample(kSameSize).text, "caf!");
}

// ── Mouse ──

TEST(SdlInput, buttons_are_held_until_released) {
	SdlInput input;
	input.Handle(Button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_LEFT));
	input.Handle(Button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_RIGHT));
	input.Handle(Button(SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_BUTTON_MIDDLE));
	input.BeginFrame();
	input.Handle(Button(SDL_EVENT_MOUSE_BUTTON_UP, SDL_BUTTON_RIGHT));

	const auto sample = input.Sample(kSameSize);

	EXPECT_TRUE(sample.left_down);
	EXPECT_FALSE(sample.right_down);
	EXPECT_TRUE(sample.middle_down);
}

TEST(SdlInput, the_position_is_in_canvas_pixels_when_the_window_is_larger) {
	// 1280 by 720 in 1920 by 1080: the Canvas fills the window at 1.5 window pixels per Canvas pixel.
	const auto fit = FitCanvas(Canvas{.width = 1280, .height = 720}, 1920, 1080);
	SdlInput input;
	input.Handle(Motion(960.0F, 540.0F, 30.0F, -15.0F));

	const auto sample = input.Sample(fit);

	EXPECT_FLOAT_EQ(sample.position.x, 640.0F);
	EXPECT_FLOAT_EQ(sample.position.y, 360.0F);
	EXPECT_FLOAT_EQ(sample.delta.x, 20.0F);
	EXPECT_FLOAT_EQ(sample.delta.y, -10.0F);
	EXPECT_FLOAT_EQ(sample.raw_delta.x, 30.0F);
	EXPECT_FLOAT_EQ(sample.raw_delta.y, -15.0F);
}

TEST(SdlInput, the_position_skips_the_bars_of_a_letterboxed_canvas) {
	// 1280 by 720 in 1280 by 1024: a 152-pixel bar above and below.
	const auto fit = FitCanvas(Canvas{.width = 1280, .height = 720}, 1280, 1024);
	SdlInput input;
	input.Handle(Motion(0.0F, 152.0F, 0.0F, 0.0F));

	const auto sample = input.Sample(fit);

	EXPECT_FLOAT_EQ(sample.position.x, 0.0F);
	EXPECT_FLOAT_EQ(sample.position.y, 0.0F);
}

TEST(SdlInput, on_a_high_density_display_the_position_maps_through_the_fit_in_pixels) {
	// A 1280 by 720 window at a pixel density of 2: 2560 by 1440 pixels, which the Canvas fills at 2x.
	const auto fit = FitCanvas(Canvas{.width = 1280, .height = 720}, 2560, 1440);
	SdlInput input;
	input.Handle(Motion(640.0F, 360.0F, 10.0F, 5.0F)); // window coordinates

	const auto sample = input.Sample(fit, 2.0F);

	EXPECT_FLOAT_EQ(sample.position.x, 640.0F);
	EXPECT_FLOAT_EQ(sample.position.y, 360.0F);
	EXPECT_FLOAT_EQ(sample.delta.x, 10.0F);
	EXPECT_FLOAT_EQ(sample.delta.y, 5.0F);
	EXPECT_FLOAT_EQ(sample.raw_delta.x, 20.0F); // window pixels
	EXPECT_FLOAT_EQ(sample.raw_delta.y, 10.0F);
}

TEST(SdlInput, motion_and_wheel_add_up_over_a_frame_and_then_reset) {
	SdlInput input;
	input.Handle(Motion(10.0F, 10.0F, 4.0F, 1.0F));
	input.Handle(Motion(13.0F, 12.0F, 3.0F, 2.0F));
	SDL_Event wheel{};
	wheel.type = SDL_EVENT_MOUSE_WHEEL;
	wheel.wheel.y = 1.0F;
	input.Handle(wheel);
	input.Handle(wheel);
	const auto first = input.Sample(kSameSize);

	input.BeginFrame();
	const auto second = input.Sample(kSameSize);

	EXPECT_FLOAT_EQ(first.delta.x, 7.0F);
	EXPECT_FLOAT_EQ(first.delta.y, 3.0F);
	EXPECT_FLOAT_EQ(first.wheel.y, 2.0F);
	EXPECT_FLOAT_EQ(second.delta.x, 0.0F);
	EXPECT_FLOAT_EQ(second.wheel.y, 0.0F);
	EXPECT_FLOAT_EQ(second.position.x, 13.0F); // the cursor stays where it was
}

} // namespace
