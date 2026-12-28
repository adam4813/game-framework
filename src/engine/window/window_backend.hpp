#pragma once

#include <string>
#include <string_view>
#include <utility>

#include <glm/vec2.hpp>

#include "engine/input/input.hpp"
#include "window_components.hpp"

namespace engine::debug {
class IDebugUiBackend;
} // namespace engine::debug

namespace engine::window {

// What one poll of the Window found.
struct WindowPoll {
	WindowState state;
	FrameClock clock;
	input::InputSample input;
	bool close_requested{false}; // the player asked to close the window since the last poll
};

// The surface a game is shown in and its link to the OS (ADR 0001). The EngineContext owns it, outside the world, so it
// closes last. This base class is the null adapter a headless world runs on (a server, a tool, the tests): it has no
// surface, keeps the Canvas size from Init, ticks a fixed 1/60 s a Frame, and its input is empty. RaylibWindow
// (window/raylib/) and SdlWindow (window/sdl/, the WebGPU build) are the real ones. A Window opens in Init and closes in its destructor.
class Window {
public:
	// `asset_root` is the directory asset paths resolve against; relative ones are against the working directory.
	explicit Window(std::string asset_root = ".") : asset_root_(std::move(asset_root)) {}
	virtual ~Window() = default;
	Window(const Window&) = delete;
	Window& operator=(const Window&) = delete;

	// Opens the window with a Canvas of `width` by `height`. Called once, before the EngineContext is created.
	virtual void Init(const int width, const int height, std::string_view /*title*/) {
		canvas_ = {.width = width, .height = height};
	}

	// Opens the Frame: takes the window's events, applies the cursor lock the game asked for, and passes the debug UI
	// its input and toggle key. An adapter feeds the library behind the real debug UI (ImGui), so a visible debug_ui must
	// be that one.
	[[nodiscard]] virtual WindowPoll
	Poll(const input::CursorLock& /*cursor_lock*/, debug::IDebugUiBackend& /*debug_ui*/) {
		clock_.time += clock_.dt;
		return {.state = {.width = canvas_.width, .height = canvas_.height}, .clock = clock_, .input = {}};
	}

	// Shows the Canvas the Renderer drew, scaled to the window.
	virtual void Present() {}

	// Applies what differs from the settings already applied.
	void ApplySettings(const WindowSettings& settings) {
		if (settings.fullscreen != applied_.fullscreen) {
			SetFullscreen(settings.fullscreen);
		}
		if (settings.frame_rate != applied_.frame_rate) {
			SetFrameRate(settings.frame_rate);
		}
		applied_ = settings;
	}
	[[nodiscard]] const WindowSettings& AppliedSettings() const { return applied_; }

	// The size the debug UI lays its panels out over, in the units its mouse input arrives in. The Canvas by default:
	// the raylib window feeds the debug UI Canvas pixels and draws it into the Canvas. The SDL3 window gives its own size,
	// since the WebGPU Renderer draws the debug UI straight onto the window.
	[[nodiscard]] virtual glm::vec2 DebugUiSize() const {
		return {static_cast<float>(canvas_.width), static_cast<float>(canvas_.height)};
	}

	[[nodiscard]] const Canvas& CanvasSize() const { return canvas_; }
	[[nodiscard]] const std::string& AssetDirectory() const { return asset_root_; }

protected:
	virtual void SetFullscreen(bool /*fullscreen*/) {}
	virtual void SetFrameRate(const FrameRate& /*rate*/) {}

private:
	std::string asset_root_;
	Canvas canvas_;
	FrameClock clock_;
	WindowSettings applied_; // a Window opens with the defaults: windowed, capped at 60
};

} // namespace engine::window
