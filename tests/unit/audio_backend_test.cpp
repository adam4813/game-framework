// The audio backend a world plays through: what audio:: calls and scripts ask of it, and the null one a headless world
// gets by itself.

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

namespace {

constexpr int kHandle = 4;
constexpr float kDt = 1.0F / 60.0F;

struct Play {
	int handle{-1};
	float pitch{0.0F};
	float volume{0.0F};
};

struct Log {
	std::vector<std::string> loads;
	std::vector<Play> plays;
	float music_volume{1.0F};
	std::vector<float> music_starts;            // the volume each track started at
	engine::audio::ISynthSource* synth{nullptr}; // the running source
	bool synth_freed{false};
	bool synth_freed_while_running{false};
};

// Loads every sound and track as kHandle, and records each play at the pitch and volume last set, and the running synth.
class RecordingAudio final : public engine::audio::IAudioBackend {
public:
	explicit RecordingAudio(std::shared_ptr<Log> log) : log_(std::move(log)) {}

	int LoadSound(const std::string_view path) override {
		log_->loads.emplace_back(path);
		return kHandle;
	}
	void SetSoundPitch(int, const float pitch) override { pitch_ = pitch; }
	void SetSoundVolume(int, const float volume) override { volume_ = volume; }
	void PlaySound(const int handle) override {
		log_->plays.push_back({.handle = handle, .pitch = pitch_, .volume = volume_});
	}
	int LoadMusic(std::string_view) override { return kHandle; }
	void SetMusicVolume(int, const float volume) override { log_->music_volume = volume; }
	void PlayMusic(int, bool) override { log_->music_starts.push_back(log_->music_volume); }
	void StartSynth(engine::audio::ISynthSource& source) override { log_->synth = &source; }
	void StopSynth() override { log_->synth = nullptr; }

private:
	std::shared_ptr<Log> log_;
	float pitch_{0.0F};
	float volume_{0.0F};
};

class SilentSource final : public engine::audio::ISynthSource {
public:
	void Render(std::span<float>) noexcept override {}
};

struct AudioWorld {
	std::shared_ptr<Log> log = std::make_shared<Log>();
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();

	AudioWorld() { engine::audio::SetBackend(World(), std::make_unique<RecordingAudio>(log)); }

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
};

TEST(AudioBackend, PlaySoundReachesTheBackendWithItsPitchAndVolume) {
	const AudioWorld w;

	EXPECT_TRUE(engine::audio::PlaySound(w.World(), kHandle, {.pitch = 1.5F, .volume = 0.25F}));

	ASSERT_EQ(w.log->plays.size(), 1U);
	EXPECT_EQ(w.log->plays[0].handle, kHandle);
	EXPECT_FLOAT_EQ(w.log->plays[0].pitch, 1.5F);
	EXPECT_FLOAT_EQ(w.log->plays[0].volume, 0.25F);
}

TEST(AudioBackend, APlaysVolumeIsScaledByTheEffectsGain) {
	const AudioWorld w;
	w.World().set<engine::audio::AudioMix>({.effects_gain = 0.5F});

	engine::audio::PlaySound(w.World(), kHandle, {.volume = 0.5F});

	ASSERT_EQ(w.log->plays.size(), 1U);
	EXPECT_FLOAT_EQ(w.log->plays[0].volume, 0.25F);
}

TEST(AudioBackend, PitchJitterSpreadsAroundThePlaysPitch) {
	const AudioWorld w;
	for (int i = 0; i < 50; ++i) {
		engine::audio::PlaySound(w.World(), kHandle, {.pitch = 2.0F, .pitch_spread = 0.1F});
	}
	for (const Play& play : w.log->plays) {
		EXPECT_GE(play.pitch, 1.8F);
		EXPECT_LE(play.pitch, 2.2F);
	}
}

TEST(AudioBackend, ASoundIsLoadedByItsAssetPath) {
	const AudioWorld w;
	const auto sfx = w.World().entity().set<engine::audio::SoundEffect>({}).add<engine::audio::UseSound>(
		engine::assets::LoadSound(w.World(), "audio/jump.wav")
	);

	EXPECT_EQ(engine::audio::SoundHandleOf(sfx), kHandle);
	EXPECT_EQ(w.log->loads, std::vector<std::string>{"./audio/jump.wav"});
}

TEST(AudioBackend, AScriptPlaysASoundAtAPitchAndVolume) {
	const AudioWorld w;
	const auto driver = w.World().entity("Driver");
	w.World().entity().child_of(driver).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void OnInit(Entity self) { PlaySound(4, 1.5f, 0.25f); }
	)"});
	engine::fixed_step::RunFrame(w.World(), kDt);
	engine::fixed_step::RunFrame(w.World(), kDt);

	ASSERT_EQ(w.log->plays.size(), 1U);
	EXPECT_EQ(w.log->plays[0].handle, kHandle);
	EXPECT_FLOAT_EQ(w.log->plays[0].pitch, 1.5F);
	EXPECT_FLOAT_EQ(w.log->plays[0].volume, 0.25F);
}

TEST(AudioBackend, ATrackIsAlreadyAtItsVolumeWhenItStarts) {
	const AudioWorld w;
	w.World().set<engine::audio::AudioMix>({.music_gain = 0.0F}); // a player who muted the music hears no blip
	w.World()
		.entity()
		.set<engine::audio::Music>({.volume = 0.5F})
		.add<engine::audio::UseMusic>(engine::assets::LoadMusic(w.World(), "audio/theme.ogg"));

	engine::fixed_step::RunFrame(w.World(), kDt);

	EXPECT_EQ(w.log->music_starts, std::vector<float>{0.0F});
}

TEST(AudioBackend, TheSynthStartsAndStopsOnTheBackend) {
	const AudioWorld w;
	SilentSource source;

	engine::audio::StartSynth(w.World(), source);
	EXPECT_EQ(w.log->synth, &source);

	engine::audio::StopSynth(w.World());
	EXPECT_EQ(w.log->synth, nullptr);
}

// A source that notes in the log when it is destroyed while the backend still renders it.
class WatchedSource final : public engine::audio::ISynthSource {
public:
	explicit WatchedSource(std::shared_ptr<Log> log) : log_(std::move(log)) {}
	~WatchedSource() override {
		log_->synth_freed = true;
		log_->synth_freed_while_running = log_->synth == this;
	}
	void Render(std::span<float>) noexcept override {}

private:
	std::shared_ptr<Log> log_;
};

struct SynthOwner {
	std::shared_ptr<WatchedSource> source;
};

TEST(AudioBackend, ClosingTheWorldStopsTheSynthBeforeTheSourceItOwnsGoes) {
	AudioWorld w;
	w.World().component<SynthOwner>();
	const auto owner = w.World().entity().set<SynthOwner>({std::make_shared<WatchedSource>(w.log)});
	engine::audio::StartSynth(w.World(), *owner.get<SynthOwner>().source);

	w.ctx.reset();

	EXPECT_TRUE(w.log->synth_freed);
	EXPECT_FALSE(w.log->synth_freed_while_running);
}

TEST(AudioBackend, AHeadlessWorldIsSilentWithNoSetup) {
	engine::EngineContext ctx;
	flecs::world& world = *ctx.GetWorld();
	const auto sfx = world.entity().set<engine::audio::SoundEffect>({}).add<engine::audio::UseSound>(
		engine::assets::LoadSound(world, "audio/jump.wav")
	);
	const auto track = world.entity().set<engine::audio::Music>({}).add<engine::audio::UseMusic>(
		engine::assets::LoadMusic(world, "audio/theme.ogg")
	);
	SilentSource source;

	sfx.get_mut<engine::audio::SoundEffect>().Fire();
	engine::audio::StartSynth(world, source);
	engine::fixed_step::RunFrame(world, kDt);
	engine::audio::StopSynth(world);

	EXPECT_EQ(engine::audio::SoundHandleOf(sfx), -1);
	EXPECT_EQ(engine::audio::MusicHandleOf(track), -1);
	EXPECT_FALSE(engine::audio::PlaySound(world, engine::audio::SoundHandleOf(sfx)));
}

TEST(AudioBackend, ANullBackendInstallsTheSilentOne) {
	const AudioWorld w;
	engine::audio::SetBackend(w.World(), nullptr);

	engine::audio::PlaySound(w.World(), kHandle);

	EXPECT_TRUE(w.log->plays.empty());
}

} // namespace
