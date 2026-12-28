#pragma once

#include <cstdint>

#include "engine/gfx/gfx.hpp"
#include "engine/window/window_backend.hpp"
#include "sdl_input.hpp"

struct SDL_Window;

namespace engine::window {

// The Window on SDL3, for the WebGPU build on desktop and the web. Its poll fills the InputSample (SdlInput), applies
// the cursor lock and WindowSettings, and feeds imgui through imgui_impl_sdl3; its graphics surface (AttachGpu) is
// what the WebGPU Renderer draws into, and Present shows it. On the web the browser's own pointer-lock and fullscreen
// state are asked directly, since SDL reports what was requested rather than what the browser granted. SDL headers stay
// in the matching .cpp.
class SdlWindow final : public Window {
public:
	// Asset paths resolve against `<exe dir>/assets` on desktop and `/assets` on the web.
	SdlWindow();
	~SdlWindow() override;

	void Init(int width, int height, std::string_view title) override;
	// Whether Init opened the window. Without one there is nothing to draw into; Init logged why.
	[[nodiscard]] bool IsOpen() const { return window_ != nullptr; }
	// Makes the window's graphics surface on `gpu` and sizes it. Call once, after Init and before the first poll.
	void AttachGpu(const gfx::Gpu& gpu);
	// The surface the Renderer draws into. Valid after AttachGpu, for as long as the window.
	[[nodiscard]] gfx::Surface& Surface() { return surface_; }

	// Asks the player in a message box over the window, waiting for the answer: true for `accept`. `decline` is the
	// default button and Escape's, so a player who dismisses the box declines. Desktop only.
	[[nodiscard]] bool Ask(std::string_view message, std::string_view accept, std::string_view decline) const;
	// Shows an error in a message box over the window, waiting until the player dismisses it. Desktop only.
	void ShowError(std::string_view message) const;

	[[nodiscard]] WindowPoll Poll(const input::CursorLock& cursor_lock, debug::IDebugUiBackend& debug_ui) override;
	void Present() override;
	// The window's size in SDL's window coordinates: imgui_impl_sdl3 lays the debug UI out over it.
	[[nodiscard]] glm::vec2 DebugUiSize() const override;

protected:
	void SetFullscreen(bool fullscreen) override;
	void SetFrameRate(const FrameRate& rate) override;

private:
	// Takes one event: to imgui while the debug UI shows, to the input, and notes a quit or a mouse press.
	void Handle(const SDL_Event& event, bool to_debug_ui);
	// Passes the game's lock request on to SDL when it changes. A browser can refuse the lock or drop it later (Esc), so
	// a lock that is wanted but not held is asked for again on a mouse press off the debug UI, the gesture the browser
	// needs. When the browser drops it, SDL's relative mode is turned off too, or SDL would drop every mouse motion.
	void ApplyCursorLock(bool wanted, bool press_on_debug_ui);
	[[nodiscard]] bool CursorLocked() const;
	// Desktop: sleeps until a capped Frame rate's next Frame is due. The browser's animation frame paces the web.
	void WaitForFrameCap() const;
	void SizeSurface();
	void UpdateClock();

	SDL_Window* window_{nullptr};
	SdlInput input_;
	gfx::Surface surface_;
	FrameRate frameRate_;
	bool cursorLockAsked_{false}; // the last request passed on to SDL
	bool closeRequested_{false};  // since the last poll
	bool mousePressed_{false};    // this poll
	FrameClock clock_;
	uint64_t startNs_{0};
	uint64_t frameStartNs_{0};
	uint64_t fpsStartNs_{0};
	int fpsFrames_{0};
	bool sdlStarted_{false}; // SDL_Init succeeded, so the destructor calls SDL_Quit
#if defined(__EMSCRIPTEN__)
	double pixelRatio_{0.0}; // the page's device pixel ratio at the last poll
#elif defined(__APPLE__)
	void* metalView_{nullptr}; // the SDL_MetalView whose layer surface_ draws into; made by AttachGpu
#endif
};

} // namespace engine::window
