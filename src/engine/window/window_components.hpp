#pragma once

#include <string>

namespace engine::window {

class Window;

// Singleton: the world's Window, owned by the EngineContext and never null. Games read and write the data below
// instead; engine code that drives the Window (PollWindow, App) uses this.
struct WindowRef {
	Window* ptr{nullptr};
};

// ── What the Window reports ──

// Singleton: the Window's clock, filled by its poll at the start of each Frame. A system's own time is
// `it.delta_time()`; this is for code outside one, and for the frame-rate overlays. A headless Window's is fixed at
// 1/60 s a Frame.
struct FrameClock {
	float dt{1.0F / 60.0F}; // seconds the last Frame took
	double time{0.0};       // seconds since the Window opened
	int fps{60};            // Frames per second over a recent stretch
};

// Singleton: the Canvas size in its own units, fixed when the Window opens. The Window scales the Canvas to fit its
// surface, so resizing the Window doesn't change this.
struct Canvas {
	int width{1280};
	int height{720};
};

// Singleton: the directory asset paths resolve against (assets::ResolveAsset), with no trailing slash.
struct AssetRoot {
	std::string path{"."};
};

// Singleton: the Window's surface as the last poll found it. The events below are raised on it, after it holds the new
// values.
struct WindowState {
	int width{1280}; // window pixels, not Canvas units
	int height{720};
	bool focused{true};
};

// ── What a game asks of the Window ──

// How Frames are paced, set apart from the simulation's Tick rate (fixed_step::FixedStepConfig): the Frame rate is how
// often the game renders, never how fast it simulates. In a browser the page's animation frame always paces Frames, so
// VSync and Uncapped are the same there and a cap can only lower the rate.
enum class FrameRateMode {
	Capped,   // at most `cap` Frames per second
	VSync,    // one Frame per display refresh
	Uncapped, // as fast as the machine allows
};

struct FrameRate {
	FrameRateMode mode{FrameRateMode::Capped};
	int cap{60}; // Frames per second; read only when mode is Capped

	bool operator==(const FrameRate&) const = default;
};

// Singleton: the settings a game asks for. The Window applies a change at its next poll.
struct WindowSettings {
	// Desktop uses a borderless window over the whole monitor. A browser grants it only just after a click or key, and
	// the player can leave it with Esc; this keeps the value asked for either way.
	bool fullscreen{false};
	FrameRate frame_rate;

	bool operator==(const WindowSettings&) const = default;
};

// Singleton: whether the app should quit. The main loop ends after a Frame that leaves `wanted` true. A game sets it to
// quit; the Window sets it when the player closes the window, just before raising CloseRequested, so a handler that
// sets it back to false keeps the game open. A browser page has no main loop to end, so there it does nothing.
struct QuitRequest {
	bool wanted{false};
};

// ── Events ──
// Raised after the poll and before the Frame's systems, on the WindowState singleton:
//
//   world.observer<const WindowState>().event<WindowResized>().each(
//       [](flecs::iter& it, size_t, const WindowState&) { const auto& size = *it.param<WindowResized>(); });

struct WindowResized {
	int width{0}; // window pixels
	int height{0};
};

struct FocusChanged {
	bool focused{false};
};

// The cursor lock the Window holds changed (input::InputSample::cursor_locked), by request or because a browser dropped
// it.
struct CursorLockChanged {
	bool locked{false};
};

// The player asked to close the window. QuitRequest::wanted is already true: a handler can save and let the game quit,
// or set it to false to keep the game open (to confirm first, say). Never raised in a browser.
struct CloseRequested {};

} // namespace engine::window
