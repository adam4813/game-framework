#pragma once

#include "engine/platform/file_save_store.hpp"
#include "engine/platform/platform.hpp"

namespace engine::platform {

// Raylib-backed Platform implementation. Raylib headers are included only in
// the matching .cpp so raylib types never leak into the rest of the codebase.
class RaylibBackend final : public Platform {
public:
	void Init(int width, int height, std::string_view title) override;
	[[nodiscard]] bool ShouldClose() const override;
	[[nodiscard]] bool HasWindow() const override { return true; }
	void Shutdown() override;
	[[nodiscard]] int Width() const override;
	[[nodiscard]] int Height() const override;
	void SetFullscreen(bool fullscreen) override;
	[[nodiscard]] bool IsFullscreen() const override;
	[[nodiscard]] float DeltaTime() const override;
	[[nodiscard]] double Time() const override;
	[[nodiscard]] std::string AssetDirectory() const override;
	[[nodiscard]] int Fps() const override;
	void SetFrameRate(const FrameRate& rate) override;

	void BeginFrame() override;
	void EndFrame() override;

	[[nodiscard]] glm::vec2 MousePosition() const override;
	[[nodiscard]] glm::vec2 MouseDelta() const override;
	[[nodiscard]] glm::vec2 MouseDeltaRaw() const override;
	void SetCursorLocked(bool locked) override;
	[[nodiscard]] bool IsCursorLocked() const override;
	[[nodiscard]] glm::vec2 MouseWheel() const override;
	[[nodiscard]] bool MousePressed(MouseButton button) const override;
	[[nodiscard]] bool MouseReleased(MouseButton button) const override;
	[[nodiscard]] bool MouseDown(MouseButton button) const override;
	[[nodiscard]] bool IsKeyDown(int key_code) const override;
	[[nodiscard]] bool IsKeyPressedRepeat(int key_code) const override;
	[[nodiscard]] bool IsMouseButtonDown(int button) const override;
	[[nodiscard]] int CharInput() const override;
	[[nodiscard]] std::string TextInput() const override;

	[[nodiscard]] DebugUi& GetDebugUi() override;

	int LoadSound(std::string_view path) override;
	void UnloadSound(int handle) override;
	void PlaySound(int handle) override;
	void SetSoundPitch(int handle, float pitch) override;
	void SetSoundVolume(int handle, float volume) override;
	int LoadMusic(std::string_view path) override;
	void UnloadMusic(int handle) override;
	void PlayMusic(int handle, bool loop) override;
	void StopMusic(int handle) override;
	void UpdateMusic(int handle) override;
	void SetMusicVolume(int handle, float volume) override;

	void StartSynth(audio::SynthSource* source) override;
	void StopSynth() override;

	void WriteSave(std::string_view name, std::string_view data) override;
	[[nodiscard]] std::string ReadSave(std::string_view name) const override;
	[[nodiscard]] bool HasSave(std::string_view name) const override;
	void DeleteSave(std::string_view name) override;
	[[nodiscard]] std::vector<std::string> ListSaves() const override;

private:
#if !defined(__EMSCRIPTEN__)
	FileSaveStore saves_{DefaultSaveDirectory()}; // the web build saves to localStorage instead
#endif
};

} // namespace engine::platform
