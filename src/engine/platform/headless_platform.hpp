#pragma once

#include <string_view>

#include "engine/platform/platform.hpp"

namespace engine::platform {

// The Platform of a headless world (a server, a tool, the tests): every audio call is a no-op, every load returns -1,
// and the debug UI is the no-op one. An EngineContext created without a Platform gets one of these.
class HeadlessPlatform : public Platform {
public:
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
	DebugUi debugUi_;
};

} // namespace engine::platform
