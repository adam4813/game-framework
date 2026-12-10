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
	[[nodiscard]] WindowPoll Poll(const input::CursorLock& cursor_lock, platform::DebugUi& debug_ui) override;
	void Present() override;

protected:
	void SetFullscreen(bool fullscreen) override;
	void SetFrameRate(const FrameRate& rate) override;
};

} // namespace engine::window
