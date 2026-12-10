// The shipped music decodes and loops: an Ogg Vorbis file the audio backend can't read only logs a warning and leaves
// the game silent.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "engine/audio/miniaudio/miniaudio_audio.hpp"

namespace {

using engine::audio::MiniaudioAudio;

constexpr std::size_t kRate = 48000;

// Seconds of sound heard from `audio` before it falls silent for good, up to `limit`. Silent passages don't count.
std::size_t SecondsHeard(MiniaudioAudio& audio, const std::size_t limit) {
	constexpr std::size_t kBlock = 480;
	std::vector<float> block(kBlock * 2);
	std::size_t frames = 0;
	auto last_heard = std::chrono::steady_clock::now();
	// The decoding thread can fall behind a test that reads faster than real time, so a short silence isn't the end.
	while (frames < limit * kRate && std::chrono::steady_clock::now() - last_heard < std::chrono::seconds{2}) {
		audio.Read(block);
		if (std::ranges::any_of(block, [](const float s) { return std::abs(s) > 1e-5F; })) {
			frames += kBlock;
			last_heard = std::chrono::steady_clock::now();
		}
		else {
			std::this_thread::sleep_for(std::chrono::milliseconds{1});
		}
	}
	return frames / kRate;
}

int Load(MiniaudioAudio& audio, const std::string& name) {
	return audio.LoadMusic(CRABNADO_TEST_ASSET_DIR "/audio/crabnado/" + name + ".ogg");
}

TEST(CrabnadoMusic, EveryTrackPlays) {
	for (const std::string name : {"title", "music", "gameover"}) {
		SCOPED_TRACE(name);
		MiniaudioAudio audio{MiniaudioAudio::Output::Offline};
		const int track = Load(audio, name);
		ASSERT_GE(track, 0);

		audio.PlayMusic(track, true);

		EXPECT_EQ(SecondsHeard(audio, 5), 5U);
	}
}

TEST(CrabnadoMusic, ATrackLoops) {
	MiniaudioAudio audio{MiniaudioAudio::Output::Offline};
	const int track = Load(audio, "gameover"); // the shortest
	ASSERT_GE(track, 0);
	audio.PlayMusic(track, false);
	const std::size_t length = SecondsHeard(audio, 600);
	ASSERT_LT(length, 600U) << "without looping it ends";

	audio.PlayMusic(track, true);

	EXPECT_EQ(SecondsHeard(audio, length + 5), length + 5);
}

} // namespace
