#include <algorithm>
#include <cmath>
#include <memory>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

namespace {

using engine::audio::PlayOptions;

constexpr int kHandle = 4;
constexpr float kTickDt = 1.0F / 60.0F;
constexpr float kSpread = 0.2F;

// Loads every sound as kHandle and records each play and pitch, so a test can see what reached the backend.
class RecordingAudio final : public engine::audio::IAudioBackend {
public:
	int LoadSound(std::string_view) override { return kHandle; }
	void PlaySound(const int handle) override { log->plays.push_back(handle); }
	void SetSoundPitch(const int, const float pitch) override { log->pitches.push_back(pitch); }

	struct Log {
		std::vector<int> plays;
		std::vector<float> pitches;
	};
	std::shared_ptr<Log> log = std::make_shared<Log>();
};

struct AudioWorld {
	std::shared_ptr<RecordingAudio::Log> log;
	std::unique_ptr<engine::EngineContext> ctx;

	AudioWorld() {
		auto audio = std::make_unique<RecordingAudio>();
		log = audio->log;
		ctx = std::make_unique<engine::EngineContext>();
		engine::audio::SetBackend(World(), std::move(audio));
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	void Frames(const int n) const {
		for (int i = 0; i < n; ++i) {
			engine::fixed_step::RunFrame(World(), kTickDt);
		}
	}
};

TEST(AudioPlayOptions, AMinGapDropsPlaysInsideTheGap) {
	const AudioWorld w;
	const PlayOptions options{.min_gap = 0.1F};

	EXPECT_TRUE(engine::audio::PlaySound(w.World(), kHandle, options));
	EXPECT_FALSE(engine::audio::PlaySound(w.World(), kHandle, options));
	w.Frames(3); // 0.05 s
	EXPECT_FALSE(engine::audio::PlaySound(w.World(), kHandle, options));
	w.Frames(4); // 0.117 s
	EXPECT_TRUE(engine::audio::PlaySound(w.World(), kHandle, options));
	EXPECT_EQ(w.log->plays.size(), 2U);
}

TEST(AudioPlayOptions, NoGapPlaysEveryTime) {
	const AudioWorld w;
	for (int i = 0; i < 5; ++i) {
		EXPECT_TRUE(engine::audio::PlaySound(w.World(), kHandle));
	}
	EXPECT_EQ(w.log->plays.size(), 5U);
}

TEST(AudioPlayOptions, ANegativeHandlePlaysNothing) {
	const AudioWorld w;
	EXPECT_FALSE(engine::audio::PlaySound(w.World(), -1));
	EXPECT_TRUE(w.log->plays.empty());
}

TEST(AudioPlayOptions, PitchStaysWithinTheSpreadAndVaries) {
	const AudioWorld w;
	for (int i = 0; i < 50; ++i) {
		engine::audio::PlaySound(w.World(), kHandle, {.pitch_spread = kSpread});
	}
	const auto& pitches = w.log->pitches;
	ASSERT_EQ(pitches.size(), 50U);
	for (const float p : pitches) {
		EXPECT_GE(p, 1.0F - kSpread);
		EXPECT_LE(p, 1.0F + kSpread);
	}
	EXPECT_NE(*std::ranges::min_element(pitches), *std::ranges::max_element(pitches));
}

TEST(AudioPlayOptions, NoSpreadPlaysAtUnitPitch) {
	const AudioWorld w;
	engine::audio::PlaySound(w.World(), kHandle);
	ASSERT_EQ(w.log->pitches.size(), 1U);
	EXPECT_FLOAT_EQ(w.log->pitches[0], 1.0F);
}

TEST(AudioPlayOptions, PitchIsReproducibleFromASeed) {
	const AudioWorld a;
	const AudioWorld b;
	engine::audio::SeedPitchJitter(a.World(), 42);
	engine::audio::SeedPitchJitter(b.World(), 42);
	for (int i = 0; i < 10; ++i) {
		engine::audio::PlaySound(a.World(), kHandle, {.pitch_spread = kSpread});
		engine::audio::PlaySound(b.World(), kHandle, {.pitch_spread = kSpread});
	}
	EXPECT_EQ(a.log->pitches, b.log->pitches);

	engine::audio::SeedPitchJitter(b.World(), 43);
	engine::audio::PlaySound(b.World(), kHandle, {.pitch_spread = kSpread});
	engine::audio::SeedPitchJitter(a.World(), 42);
	engine::audio::PlaySound(a.World(), kHandle, {.pitch_spread = kSpread});
	EXPECT_NE(a.log->pitches.back(), b.log->pitches.back());
}

TEST(AudioPlayOptions, JitterConsumesNoGameplayRng) {
	const AudioWorld w;
	const auto before = w.World().get<engine::ecs::RngState>().seed;
	for (int i = 0; i < 10; ++i) {
		engine::audio::PlaySound(w.World(), kHandle, {.pitch_spread = kSpread});
	}
	EXPECT_EQ(w.World().get<engine::ecs::RngState>().seed, before);
}

TEST(AudioPlayOptions, ASoundEffectFromJsonCarriesItsOptionsAndPlaysUnderThem) {
	const AudioWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Clink", "components": {"sound_effect": {"path": "audio/clink.wav", "min_gap": 0.5, "pitch_spread": 0.1}}}
	]})");
	const auto clink = w.World().lookup("Clink");
	const auto& sfx = clink.get<engine::audio::SoundEffect>();
	EXPECT_FLOAT_EQ(sfx.min_gap, 0.5F);
	EXPECT_FLOAT_EQ(sfx.pitch_spread, 0.1F);

	for (int i = 0; i < 5; ++i) {
		clink.get_mut<engine::audio::SoundEffect>().Fire();
		w.Frames(1);
	}
	EXPECT_EQ(w.log->plays.size(), 1U);
	EXPECT_GE(w.log->pitches[0], 0.9F);
	EXPECT_LE(w.log->pitches[0], 1.1F);
}

TEST(AudioPlayOptions, FindSoundResolvesANameToItsHandle) {
	const AudioWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Clink", "components": {"sound_effect": {"path": "audio/clink.wav"}}},
		{"name": "Chime", "components": {"sound_effect": {"name": "bell", "path": "audio/chime.wav"}}}
	]})");
	EXPECT_EQ(engine::audio::FindSound(w.World(), "Clink"), kHandle);
	EXPECT_EQ(engine::audio::FindSound(w.World(), "bell"), kHandle);
	EXPECT_EQ(engine::audio::FindSound(w.World(), "Chime"), -1);
	EXPECT_EQ(engine::audio::FindSound(w.World(), "nope"), -1);
}

TEST(AudioPlayOptions, AScriptNamesASoundAndPlaysItWithOptions) {
	const AudioWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Clink", "components": {"sound_effect": {"path": "audio/clink.wav"}}}
	]})");
	const auto driver = w.World().entity("Driver");
	w.World().entity().child_of(driver).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void Tick(Entity self, float dt) {
			int h = FindSound("Clink");
			PlaySoundOptions(h, 10.0f, 0.1f);
			PlaySoundOptions(h, 10.0f, 0.1f);
		}
	)"});
	w.Frames(3);
	EXPECT_EQ(w.log->plays.size(), 1U);
	EXPECT_EQ(w.log->plays[0], kHandle);
}

} // namespace
