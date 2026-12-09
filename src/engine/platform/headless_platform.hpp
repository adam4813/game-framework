#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/platform/platform.hpp"

namespace engine::platform {

// The Platform with no window, GPU, input or audio: a headless server world, a tool, the tests. What "no window"
// means lives here. HasWindow() is false, every audio and window call is a no-op, every query returns a neutral
// value (no keys down, mouse at the origin), and every load returns -1. Asset paths resolve against the directory
// given at construction, as the desktop Platform resolves them against its own, so a headless world can load
// colliders, ROMs and level files by asset path. An EngineContext created without a Platform gets one of these.
class HeadlessPlatform : public Platform {
public:
	// `assetDirectory` is what AssetDirectory() reports; relative paths are against the working directory.
	explicit HeadlessPlatform(std::string assetDirectory = ".") : assetDirectory_(std::move(assetDirectory)) {}

	// Init records the canvas size Width() and Height() report (1280 x 720 until called); there is no window.
	void Init(const int width, const int height, std::string_view) override {
		width_ = width;
		height_ = height;
	}
	[[nodiscard]] bool ShouldClose() const override { return false; }
	void Shutdown() override {}
	[[nodiscard]] bool HasWindow() const override { return false; }
	[[nodiscard]] int Width() const override { return width_; }
	[[nodiscard]] int Height() const override { return height_; }
	void SetFullscreen(bool) override {}
	[[nodiscard]] bool IsFullscreen() const override { return false; }
	// No frame clock: a fixed 1/60 s. A headless loop passes its own measured dt to fixed_step::RunFrame().
	[[nodiscard]] float DeltaTime() const override { return 1.0F / 60.0F; }
	[[nodiscard]] double Time() const override { return 0.0; }
	[[nodiscard]] std::string AssetDirectory() const override { return assetDirectory_; }
	[[nodiscard]] int Fps() const override { return 0; }
	// No window to pace: the headless loop decides how often to run a Frame.
	void SetFrameRate(const FrameRate&) override {}

	void BeginFrame() override {}
	void EndFrame() override {}

	[[nodiscard]] glm::vec2 MousePosition() const override { return {}; }
	[[nodiscard]] glm::vec2 MouseDelta() const override { return {}; }
	[[nodiscard]] glm::vec2 MouseDeltaRaw() const override { return {}; }
	[[nodiscard]] glm::vec2 MouseWheel() const override { return {}; }
	// Remembers the request, so a game that locks the cursor reads back what it asked for.
	void SetCursorLocked(const bool locked) override { cursorLocked_ = locked; }
	[[nodiscard]] bool IsCursorLocked() const override { return cursorLocked_; }
	[[nodiscard]] bool MousePressed(MouseButton) const override { return false; }
	[[nodiscard]] bool MouseReleased(MouseButton) const override { return false; }
	[[nodiscard]] bool MouseDown(MouseButton) const override { return false; }
	[[nodiscard]] bool IsKeyDown(int) const override { return false; }
	[[nodiscard]] bool IsKeyPressedRepeat(int) const override { return false; }
	[[nodiscard]] bool IsMouseButtonDown(int) const override { return false; }
	[[nodiscard]] int CharInput() const override { return 0; }
	[[nodiscard]] std::string TextInput() const override { return {}; }

	DebugUi& GetDebugUi() override { return debugUi_; }

	int LoadSound(std::string_view) override { return -1; }
	void UnloadSound(int) override {}
	void PlaySound(int) override {}
	void SetSoundPitch(int, float) override {}
	void SetSoundVolume(int, float) override {}
	int LoadMusic(std::string_view) override { return -1; }
	void UnloadMusic(int) override {}
	void PlayMusic(int, bool) override {}
	void StopMusic(int) override {}
	void UpdateMusic(int) override {}
	void SetMusicVolume(int, float) override {}

	void StartSynth(audio::SynthSource*) override {}
	void StopSynth() override {}

private:
	std::string assetDirectory_;
	int width_ = 1280;
	int height_ = 720;
	bool cursorLocked_ = false;
	DebugUi debugUi_;
};

} // namespace engine::platform
