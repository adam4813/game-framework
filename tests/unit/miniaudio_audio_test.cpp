// MiniaudioAudio with no device: each test pulls the mix a player would hear and checks the samples.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "engine/audio/audio.hpp"
#include "engine/audio/miniaudio/miniaudio_audio.hpp"
#include "temp_directory.hpp"

namespace {

using engine::audio::MiniaudioAudio;

constexpr int kRate = 48000;
constexpr float kGain = 0.6875F; // the level raylib mixed a centered sound at
constexpr float kTolerance = 1e-3F;
// A sound whose pitch can change comes out of the resampler this many frames late.
constexpr std::size_t kResamplerDelay = 1;

// A 16-bit mono WAV file holding `samples`.
std::string Wav(const std::vector<float>& samples, const int rate = kRate) {
	std::string file;
	const auto put = [&file](const std::uint32_t value, const int bytes) {
		for (int i = 0; i < bytes; ++i) {
			file.push_back(static_cast<char>((value >> (8 * i)) & 0xFFU));
		}
	};
	const auto data_bytes = static_cast<std::uint32_t>(samples.size() * 2);
	file += "RIFF";
	put(36 + data_bytes, 4);
	file += "WAVEfmt ";
	put(16, 4);
	put(1, 2); // PCM
	put(1, 2); // mono
	put(static_cast<std::uint32_t>(rate), 4);
	put(static_cast<std::uint32_t>(rate) * 2, 4);
	put(2, 2);
	put(16, 2);
	file += "data";
	put(data_bytes, 4);
	for (const float sample : samples) {
		put(static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(sample * 32767.0F))), 2);
	}
	return file;
}

std::vector<float> Level(const float level, const std::size_t frames) { return std::vector<float>(frames, level); }

class MiniaudioAudioTest : public testing::Test {
protected:
	// Writes a WAV file of `samples` and returns its path.
	[[nodiscard]] std::string
	File(const std::string& name, const std::vector<float>& samples, const int rate = kRate) const {
		dir.Write(name, Wav(samples, rate));
		return dir.Path(name);
	}

	// The next `frames` of the mix, the left channel only, after checking that the right one is the same.
	std::vector<float> Hear(const std::size_t frames) {
		std::vector<float> stereo(frames * 2);
		audio.Read(stereo);
		std::vector<float> left(frames);
		for (std::size_t i = 0; i < frames; ++i) {
			left[i] = stereo[i * 2];
			EXPECT_FLOAT_EQ(stereo[i * 2], stereo[i * 2 + 1]);
		}
		return left;
	}

	// How many of the next `frames` aren't silent.
	std::size_t AudibleFrames(const std::size_t frames) {
		const auto heard = Hear(frames);
		return static_cast<std::size_t>(std::ranges::count_if(heard, [](const float s) {
			return std::abs(s) > 0.01F;
		}));
	}

	// One per test: ctest may run them at the same time, each in its own process.
	test_support::TempDirectory dir{
		std::string{"miniaudio_"} + testing::UnitTest::GetInstance()->current_test_info()->name()
	};
	MiniaudioAudio audio{MiniaudioAudio::Output::Offline};
};

// ── Sounds ──

TEST_F(MiniaudioAudioTest, ASoundPlaysOnceAtItsRecordedLevel) {
	const int sound = audio.LoadSound(File("beep.wav", Level(0.5F, 4800)));
	ASSERT_GE(sound, 0);
	EXPECT_EQ(AudibleFrames(480), 0U) << "nothing plays until asked";

	audio.PlaySound(sound);

	const auto heard = Hear(4800);
	EXPECT_NEAR(heard[kResamplerDelay], 0.5F * kGain, kTolerance);
	EXPECT_NEAR(heard.back(), 0.5F * kGain, kTolerance);
	EXPECT_LE(AudibleFrames(4800), kResamplerDelay);
}

TEST_F(MiniaudioAudioTest, ASoundRecordedAtAnotherRateKeepsItsLength) {
	const int sound = audio.LoadSound(File("cd.wav", Level(0.5F, 4410), 44100)); // a tenth of a second

	audio.PlaySound(sound);

	EXPECT_NEAR(static_cast<double>(AudibleFrames(9600)), 4800.0, 10.0);
}

TEST_F(MiniaudioAudioTest, VolumeScalesASoundsNextPlay) {
	const int sound = audio.LoadSound(File("beep.wav", Level(0.5F, 4800)));

	audio.SetSoundVolume(sound, 0.5F);
	audio.PlaySound(sound);

	EXPECT_NEAR(Hear(480).back(), 0.25F * kGain, kTolerance);
}

TEST_F(MiniaudioAudioTest, AnOctaveUpPlaysInHalfTheTime) {
	const int sound = audio.LoadSound(File("beep.wav", Level(0.5F, 4800)));

	audio.SetSoundPitch(sound, 2.0F);
	audio.PlaySound(sound);

	EXPECT_NEAR(static_cast<double>(AudibleFrames(9600)), 2400.0, 10.0);
}

TEST_F(MiniaudioAudioTest, PlayingASoundAgainRestartsIt) {
	std::vector<float> samples = Level(0.2F, 1000);
	samples.insert(samples.end(), 4000, 0.8F);
	const int sound = audio.LoadSound(File("step.wav", samples));
	audio.PlaySound(sound);
	ASSERT_NEAR(Hear(1700).back(), 0.8F * kGain, kTolerance);

	audio.PlaySound(sound);

	const auto heard = Hear(5000);
	EXPECT_NEAR(heard[kResamplerDelay], 0.2F * kGain, kTolerance);
	EXPECT_NEAR(heard[990], 0.2F * kGain, kTolerance);
	EXPECT_NEAR(heard[1010], 0.8F * kGain, kTolerance);
}

TEST_F(MiniaudioAudioTest, AFinishedSoundPlaysAgain) {
	const int sound = audio.LoadSound(File("beep.wav", Level(0.5F, 1000)));
	// Up to and past its end in small steps, so a replay also lands on the very block it ended in.
	for (std::size_t played = 900; played <= 2000; played += 50) {
		audio.PlaySound(sound);
		(void) Hear(played);

		audio.PlaySound(sound);
		EXPECT_NEAR(static_cast<double>(AudibleFrames(3000)), 1000.0, 2.0) << "replayed after " << played << " frames";
	}
}

TEST_F(MiniaudioAudioTest, TwoSoundsMix) {
	const int low = audio.LoadSound(File("low.wav", Level(0.1F, 4800)));
	const int high = audio.LoadSound(File("high.wav", Level(0.3F, 4800)));

	audio.PlaySound(low);
	audio.PlaySound(high);

	EXPECT_NEAR(Hear(480).back(), 0.4F * kGain, kTolerance);
}

TEST_F(MiniaudioAudioTest, AFileThatCantBeReadHasNoHandle) {
	dir.Write("broken.wav", "not audio");

	EXPECT_EQ(audio.LoadSound(dir.Path("missing.wav")), -1);
	EXPECT_EQ(audio.LoadSound(dir.Path("broken.wav")), -1);
	EXPECT_EQ(audio.LoadMusic(dir.Path("missing.ogg")), -1);
}

TEST_F(MiniaudioAudioTest, AnUnloadedSoundIsSilentAndItsFileLoadsAgain) {
	const std::string path = File("beep.wav", Level(0.5F, 4800));
	const int sound = audio.LoadSound(path);
	EXPECT_EQ(audio.LoadSound(path), sound) << "a loaded path keeps its handle";
	audio.PlaySound(sound);

	audio.UnloadSound(sound);
	audio.PlaySound(sound);
	audio.SetSoundVolume(sound, 1.0F);
	EXPECT_EQ(AudibleFrames(480), 0U);

	const int reloaded = audio.LoadSound(path);
	EXPECT_NE(reloaded, sound);
	audio.PlaySound(reloaded);
	EXPECT_GE(AudibleFrames(480), 480U - kResamplerDelay);
}

TEST_F(MiniaudioAudioTest, AnUnknownHandleIsIgnored) {
	for (const int handle : {-1, 0, 7}) {
		audio.PlaySound(handle);
		audio.SetSoundPitch(handle, 2.0F);
		audio.UnloadSound(handle);
		audio.PlayMusic(handle, true);
		audio.SetMusicVolume(handle, 0.5F);
		audio.StopMusic(handle);
		audio.UnloadMusic(handle);
	}
	EXPECT_EQ(AudibleFrames(480), 0U);
}

// ── Music ──

// Music is decoded on another thread, which a test reading faster than real time outruns: it hears a gap there. So a
// music test counts what it hears over as many reads as it takes.
class MiniaudioMusicTest : public MiniaudioAudioTest {
protected:
	// Reads until `frames` audible ones were heard, or nothing was for half a second. Returns how many were.
	std::size_t HearUpTo(const std::size_t frames) {
		constexpr std::size_t kBlock = 480;
		std::size_t heard = 0;
		auto last_heard = std::chrono::steady_clock::now();
		while (heard < frames && std::chrono::steady_clock::now() - last_heard < std::chrono::milliseconds{500}) {
			if (const std::size_t audible = AudibleFrames(kBlock); audible > 0) {
				heard += audible;
				last_heard = std::chrono::steady_clock::now();
			}
			else {
				std::this_thread::sleep_for(std::chrono::milliseconds{1});
			}
		}
		return heard;
	}
};

TEST_F(MiniaudioMusicTest, ATrackPlaysToItsEndOnce) {
	const int track = audio.LoadMusic(File("track.wav", Level(0.5F, kRate * 3))); // longer than the stream's buffer
	ASSERT_GE(track, 0);
	EXPECT_EQ(AudibleFrames(480), 0U) << "nothing plays until asked";

	audio.PlayMusic(track, false);

	EXPECT_EQ(HearUpTo(kRate * 10), static_cast<std::size_t>(kRate * 3));
}

TEST_F(MiniaudioMusicTest, ALoopingTrackKeepsPlayingPastItsEnd) {
	const int track = audio.LoadMusic(File("track.wav", Level(0.5F, kRate * 3)));

	audio.PlayMusic(track, true);

	EXPECT_GE(HearUpTo(kRate * 10), static_cast<std::size_t>(kRate * 10));
}

TEST_F(MiniaudioMusicTest, AVolumeChangeReachesAPlayingTrack) {
	const int track = audio.LoadMusic(File("track.wav", Level(0.5F, kRate)));
	audio.PlayMusic(track, true);
	ASSERT_NEAR(Hear(480).back(), 0.5F * kGain, kTolerance);

	audio.SetMusicVolume(track, 0.5F);

	EXPECT_NEAR(Hear(480).back(), 0.25F * kGain, kTolerance);
}

TEST_F(MiniaudioMusicTest, AStoppedTrackIsSilentAndPlaysAgainFromTheStart) {
	std::vector<float> samples = Level(0.2F, kRate / 2);
	samples.insert(samples.end(), kRate / 2, 0.8F);
	const int track = audio.LoadMusic(File("track.wav", samples));
	audio.PlayMusic(track, true);
	ASSERT_NEAR(Hear(kRate * 3 / 4).back(), 0.8F * kGain, kTolerance);

	audio.StopMusic(track);
	EXPECT_EQ(AudibleFrames(4800), 0U);

	audio.PlayMusic(track, true);
	ASSERT_GT(HearUpTo(1), 0U); // the rewind is done on the decoding thread
	EXPECT_NEAR(Hear(480).back(), 0.2F * kGain, kTolerance);
}

TEST_F(MiniaudioMusicTest, AnUnloadedTrackIsSilent) {
	const int track = audio.LoadMusic(File("track.wav", Level(0.5F, kRate)));
	audio.PlayMusic(track, true);
	ASSERT_EQ(AudibleFrames(480), 480U);

	audio.UnloadMusic(track);
	audio.PlayMusic(track, true);

	EXPECT_EQ(AudibleFrames(4800), 0U);
}

// ── Synth ──

// A small voice built from the DSP blocks: a glided sine through a low-pass, under an envelope that a trigger starts.
class Voice final : public engine::audio::SynthSource {
public:
	engine::audio::SynthTrigger pluck;
	int renders{0};

	Voice() {
		envelope_.Configure(0.001F, 0.5F, engine::audio::kSynthSampleRate);
		glide_.Configure(0.02F, engine::audio::kSynthSampleRate);
	}

	void Render(const std::span<float> out) noexcept override {
		++renders;
		if (pluck.Consume()) {
			envelope_.Trigger();
		}
		for (float& s : out) {
			const float tone = oscillator_.Next(glide_.Next(440.0F), engine::audio::kSynthSampleRate);
			s = filter_.Process(tone) * envelope_.Next();
		}
	}

private:
	engine::audio::SineOsc oscillator_;
	engine::audio::OnePole glide_;
	engine::audio::AdEnvelope envelope_;
	engine::audio::Biquad filter_{engine::audio::Biquad::LowPass(2000.0F, 0.707F, engine::audio::kSynthSampleRate)};
};

TEST_F(MiniaudioAudioTest, TheSynthIsHeardSampleForSample) {
	// The same voice rendered directly, with no backend, is what the player must hear.
	Voice direct;
	direct.pluck.Fire();
	std::vector<float> expected(4800);
	direct.Render(expected);

	Voice voice;
	voice.pluck.Fire();
	audio.StartSynth(voice);

	// In uneven blocks, since a device may ask for any size.
	std::vector<float> heard;
	for (const std::size_t block : {1U, 7U, 333U, 512U, 1025U, 2048U, 874U}) {
		const auto next = Hear(block);
		heard.insert(heard.end(), next.begin(), next.end());
	}
	ASSERT_EQ(heard.size(), expected.size());
	for (std::size_t i = 0; i < expected.size(); ++i) {
		ASSERT_NEAR(heard[i], expected[i] * kGain, 1e-5F) << "sample " << i;
	}
	EXPECT_GT(*std::ranges::max_element(heard), 0.1F);
}

TEST_F(MiniaudioAudioTest, AStoppedSynthIsSilentAndNoLongerRendered) {
	Voice voice;
	voice.pluck.Fire();
	audio.StartSynth(voice);
	ASSERT_GT(AudibleFrames(480), 0U);

	audio.StopSynth();

	const int renders = voice.renders;
	EXPECT_EQ(AudibleFrames(480), 0U);
	EXPECT_EQ(voice.renders, renders);
}

TEST_F(MiniaudioAudioTest, StartingAnotherSynthReplacesTheRunningOne) {
	Voice first;
	Voice second;
	audio.StartSynth(first);
	(void) Hear(480);

	audio.StartSynth(second);

	const int renders = first.renders;
	second.pluck.Fire();
	EXPECT_GT(AudibleFrames(480), 0U);
	EXPECT_EQ(first.renders, renders);
}

} // namespace
