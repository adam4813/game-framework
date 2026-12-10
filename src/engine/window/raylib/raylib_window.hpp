#pragma once

#include "engine/window/window_backend.hpp"

namespace engine::window {

// The Window on raylib, for desktop and the web. One per process: raylib has a single window. Raylib headers stay in
// the matching .cpp.
class RaylibWindow final : public Window {
public:
	// Asset paths resolve against `<exe dir>/assets` on desktop and `/assets` on the web.
	RaylibWindow();
	~RaylibWindow() override;

	void Init(int width, int height, std::string_view title) override;
	[[nodiscard]] WindowPoll Poll(const input::CursorLock& cursor_lock, debug::IDebugUiBackend& debug_ui) override;
	void Present() override;

protected:
	void SetFullscreen(bool fullscreen) override;
	void SetFrameRate(const FrameRate& rate) override;

private:
	// Passes the game's lock request on to raylib when it changes. A browser can refuse the lock or drop it later (Esc),
	// so a lock that is wanted but not held is asked for again on a mouse press, the gesture the browser needs, unless
	// the press is on a debug panel. On desktop the lock holds once asked for. Leaves raylib's mouse offset and scale at
	// none.
	void ApplyCursorLock(bool wanted, bool press_on_debug_ui);

	bool cursor_lock_asked_{false}; // the last request passed on to raylib
};

} // namespace engine::window
