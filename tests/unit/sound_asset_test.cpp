// Sound and music Assets: one entity per path shared through (UseSound, sound) / (UseMusic, music) pairs and
// refcounted by them. The audio module loads each Asset's file once and unloads it with the Asset.

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::audio::Music;
using engine::audio::SoundEffect;
using engine::audio::UseMusic;
using engine::audio::UseSound;

namespace {

constexpr int kSoundHandle = 3;
constexpr int kMusicHandle = 5;
constexpr float kDt = 1.0F / 60.0F;

// Loads every sound as kSoundHandle and every track as kMusicHandle (or fails them all), and records each load,
// unload and stop, so a test can see what the audio module asked of the backend.
class RecordingAudio final : public engine::audio::IAudioBackend {
public:
	struct Log {
		bool fail{false};
		int sound_loads{0};
		int music_loads{0};
		std::vector<int> sound_unloads;
		std::vector<int> music_unloads;
		std::vector<int> music_stops;
	};

	int LoadSound(std::string_view) override {
		++log->sound_loads;
		return log->fail ? -1 : kSoundHandle;
	}
	void UnloadSound(const int handle) override { log->sound_unloads.push_back(handle); }
	int LoadMusic(std::string_view) override {
		++log->music_loads;
		return log->fail ? -1 : kMusicHandle;
	}
	void UnloadMusic(const int handle) override { log->music_unloads.push_back(handle); }
	void StopMusic(const int handle) override { log->music_stops.push_back(handle); }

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

	[[nodiscard]] flecs::entity Sfx(const std::string_view path) const {
		return World().entity().set<SoundEffect>({}).add<UseSound>(engine::assets::LoadSound(World(), path));
	}
	[[nodiscard]] flecs::entity Track(const std::string_view path) const {
		return World().entity().set<Music>({}).add<UseMusic>(engine::assets::LoadMusic(World(), path));
	}
};

TEST(SoundAsset, TwoUsersOfOnePathShareOneAssetAndOneLoad) {
	const AudioWorld w;
	const auto a = w.Sfx("audio/jump.wav");
	const auto b = w.Sfx("audio/jump.wav");

	EXPECT_EQ(a.target<UseSound>(), b.target<UseSound>());
	EXPECT_EQ(engine::audio::SoundHandleOf(a), kSoundHandle);
	EXPECT_EQ(engine::audio::SoundHandleOf(b), kSoundHandle);
	EXPECT_EQ(w.log->sound_loads, 1);
}

TEST(SoundAsset, ASoundIsLoadedWhenAPairFirstNamesIt) {
	const AudioWorld w;
	const auto e = w.Sfx("audio/jump.wav");

	EXPECT_EQ(w.log->sound_loads, 1) << "loaded before its first play";
	EXPECT_EQ(e.target<UseSound>().get<engine::audio::SoundHandle>().handle, kSoundHandle);
}

TEST(SoundAsset, TheSoundOutlivesAllButItsLastUser) {
	const AudioWorld w;
	const auto a = w.Sfx("audio/jump.wav");
	const auto b = w.Sfx("audio/jump.wav");
	const auto asset = a.target<UseSound>();

	a.destruct();
	engine::fixed_step::RunFrame(w.World(), kDt);
	EXPECT_TRUE(asset.is_alive());
	EXPECT_TRUE(w.log->sound_unloads.empty());

	b.remove<UseSound>(flecs::Wildcard);
	engine::fixed_step::RunFrame(w.World(), kDt);
	EXPECT_FALSE(asset.is_alive());
	EXPECT_EQ(w.log->sound_unloads, std::vector{kSoundHandle});
}

TEST(SoundAsset, APathLoadedAgainIsANewAssetAndANewLoad) {
	const AudioWorld w;
	w.Sfx("audio/jump.wav").destruct();
	engine::fixed_step::RunFrame(w.World(), kDt);
	const auto again = w.Sfx("audio/jump.wav");

	EXPECT_EQ(engine::audio::SoundHandleOf(again), kSoundHandle);
	EXPECT_EQ(w.log->sound_loads, 2);
}

TEST(SoundAsset, AFailedFileIsTriedOnceWhileItsAssetLives) {
	const AudioWorld w;
	w.log->fail = true;
	const auto e = w.Sfx("audio/missing.wav");

	for (int i = 0; i < 5; ++i) {
		e.get_mut<SoundEffect>().Fire();
		engine::fixed_step::RunFrame(w.World(), kDt);
		EXPECT_EQ(engine::audio::SoundHandleOf(e), -1);
	}
	EXPECT_EQ(w.log->sound_loads, 1);

	e.destruct();
	engine::fixed_step::RunFrame(w.World(), kDt);
	EXPECT_TRUE(w.log->sound_unloads.empty()) << "a failed load has nothing to unload";
}

TEST(SoundAsset, ASoundAndAMusicTrackOfOnePathAreTwoAssets) {
	const AudioWorld w;
	const auto sfx = w.Sfx("audio/theme.ogg");
	const auto track = w.Track("audio/theme.ogg");

	EXPECT_NE(sfx.target<UseSound>(), track.target<UseMusic>());
	EXPECT_EQ(engine::audio::SoundHandleOf(sfx), kSoundHandle);
	EXPECT_EQ(engine::audio::MusicHandleOf(track), kMusicHandle);
}

TEST(MusicAsset, TheLastUserGoingUnloadsTheTrack) {
	const AudioWorld w;
	const auto a = w.Track("audio/theme.ogg");
	const auto b = w.Track("audio/theme.ogg");
	EXPECT_EQ(w.log->music_loads, 1);

	a.destruct();
	engine::fixed_step::RunFrame(w.World(), kDt);
	EXPECT_TRUE(w.log->music_unloads.empty());
	b.destruct();
	engine::fixed_step::RunFrame(w.World(), kDt);
	EXPECT_EQ(w.log->music_unloads, std::vector{kMusicHandle});
}

TEST(MusicAsset, RemovingMusicStopsItsTrack) {
	const AudioWorld w;
	const auto track = w.Track("audio/theme.ogg");
	engine::fixed_step::RunFrame(w.World(), kDt);
	ASSERT_TRUE(track.get<Music>().playing);

	track.remove<Music>();

	EXPECT_EQ(w.log->music_stops, std::vector{kMusicHandle});
}

// Where a test script writes the paths it read.
struct AudioProbe {
	std::string sound{"unset"};
	std::string track{"unset"};
	std::string removed{"unset"};
};

TEST(AudioScript, ScriptsPointAnEntityAtASoundAndATrackAndReadThemBack) {
	const AudioWorld w;
	const flecs::world& world = w.World();
	world.component<AudioProbe>()
		.member(&AudioProbe::sound, "sound")
		.member(&AudioProbe::track, "track")
		.member(&AudioProbe::removed, "removed");
	engine::scripting::RegisterComponentForScripts(world, world.component<AudioProbe>());
	const auto e = world.entity("Speaker").set<AudioProbe>({});
	world.entity().child_of(e).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void OnInit(Entity self) {
			self.SetSound("audio/jump.wav");
			string sound = self.GetSound();
			self.SetSound("");
			self.SetMusicTrack("audio/theme.ogg");
			AudioProbe@ p = self.GetAudioProbe(); // after the setters: each moves the entity, and a handle with it
			p.sound = sound;
			p.removed = self.GetSound();
			p.track = self.GetMusicTrack();
		}
	)"});

	for (int i = 0; i < 3; ++i) {
		engine::fixed_step::RunFrame(w.World(), kDt);
	}

	EXPECT_EQ(e.get<AudioProbe>().sound, "./audio/jump.wav");
	EXPECT_EQ(e.get<AudioProbe>().removed, "");
	EXPECT_EQ(e.get<AudioProbe>().track, "./audio/theme.ogg");
	EXPECT_FALSE(e.has<UseSound>(flecs::Wildcard));
	EXPECT_EQ(engine::audio::MusicHandleOf(e), kMusicHandle);
}

} // namespace
