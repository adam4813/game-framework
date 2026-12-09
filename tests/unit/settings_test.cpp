#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "engine/engine.hpp"
#include "engine/save/file/file_save_store.hpp"

namespace {

namespace settings = engine::settings;

constexpr std::string_view kSlot = "test_settings";
constexpr float kDt = 1.0F / 60.0F;

// A game's own settings section, with one field of each kind the module handles and one it skips.
struct VideoSettings {
	bool fullscreen{false};
	float brightness{0.5F};
	std::int32_t fps_cap{60};
	std::string preset{"high"}; // not a field type: neither saved nor shown
};

// A headless platform that loads every sound and track as a fresh handle and records what it was told.
class RecordingPlatform final : public engine::platform::HeadlessPlatform {
public:
	int LoadSound(const std::string_view path) override { return Handle(path); }
	int LoadMusic(const std::string_view path) override { return Handle(path); }
	void SetSoundVolume(const int handle, const float volume) override { (*soundVolumes)[handle] = volume; }
	void SetMusicVolume(const int handle, const float volume) override { (*musicVolumes)[handle] = volume; }
	void PlaySound(const int handle) override { plays->push_back(handle); }
	void SetFullscreen(const bool fullscreen) override { *fullscreenState = fullscreen; }

	std::shared_ptr<std::map<int, float>> soundVolumes = std::make_shared<std::map<int, float>>();
	std::shared_ptr<std::map<int, float>> musicVolumes = std::make_shared<std::map<int, float>>();
	std::shared_ptr<std::vector<int>> plays = std::make_shared<std::vector<int>>();
	std::shared_ptr<bool> fullscreenState = std::make_shared<bool>(false);

private:
	int Handle(const std::string_view path) {
		const auto [it, added] = handles_.try_emplace(std::string{path}, static_cast<int>(handles_.size()));
		return it->second;
	}
	std::map<std::string, int> handles_;
};

// Saves to files in a directory, counting the writes.
class CountingSaveStore final : public engine::save::ISaveBackend {
public:
	explicit CountingSaveStore(const std::filesystem::path& directory) : files_(directory) {}

	void Write(const std::string_view name, const std::string_view data) override {
		files_.Write(name, data);
		++*writes;
	}
	[[nodiscard]] std::string Read(const std::string_view name) const override { return files_.Read(name); }
	[[nodiscard]] bool Has(const std::string_view name) const override { return files_.Has(name); }
	void Delete(const std::string_view name) override { files_.Delete(name); }
	[[nodiscard]] std::vector<std::string> List() const override { return files_.List(); }

	std::shared_ptr<int> writes = std::make_shared<int>(0);

private:
	engine::save::FileSaveStore files_;
};

// An engine world over a RecordingPlatform whose save slots live in a directory of its own.
struct SettingsWorld {
	std::shared_ptr<std::map<int, float>> soundVolumes;
	std::shared_ptr<std::map<int, float>> musicVolumes;
	std::shared_ptr<std::vector<int>> plays;
	std::shared_ptr<bool> fullscreenState;
	std::shared_ptr<int> writes;
	std::unique_ptr<engine::EngineContext> ctx;

	explicit SettingsWorld(const std::filesystem::path& saveDir) {
		auto platform = std::make_unique<RecordingPlatform>();
		soundVolumes = platform->soundVolumes;
		musicVolumes = platform->musicVolumes;
		plays = platform->plays;
		fullscreenState = platform->fullscreenState;
		ctx = std::make_unique<engine::EngineContext>(std::move(platform));
		auto saves = std::make_unique<CountingSaveStore>(saveDir);
		writes = saves->writes;
		engine::save::SetBackend(World(), std::move(saves));
		ctx->GetModuleRegistry().Import(World(), {"settings"});
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] nlohmann::json Slot() const { return nlohmann::json::parse(engine::save::Read(World(), kSlot)); }
	void WriteSlot(const std::string_view text) const { engine::save::Write(World(), kSlot, text); }

	// Registers VideoSettings as the "video" section, applied to fullscreen.
	void RegisterVideo() const {
		World()
			.component<VideoSettings>()
			.member<bool>("fullscreen")
			.member<float>("brightness")
			.range(0.2, 1.0)
			.member<std::int32_t>("fps_cap")
			.range(30.0, 240.0)
			.member<std::string>("preset");
		settings::RegisterSettings<VideoSettings>(World(), "video", [](const flecs::world& w, const VideoSettings& v) {
			w.get<engine::platform::PlatformRef>().ptr->SetFullscreen(v.fullscreen);
		});
	}
};

class SettingsTest : public testing::Test {
protected:
	void SetUp() override {
		dir = std::filesystem::temp_directory_path() / ("settings_test_" + std::to_string(counter++));
		std::filesystem::remove_all(dir);
	}
	void TearDown() override { std::filesystem::remove_all(dir); }

	[[nodiscard]] SettingsWorld Make() const { return SettingsWorld{dir}; }

	std::filesystem::path dir;
	static inline int counter = 0;
};

TEST_F(SettingsTest, EverySectionRoundTripsThroughASaveSlot) {
	{
		const auto first = Make();
		first.RegisterVideo();
		settings::LoadSettings(first.World(), kSlot);
		first.World().set<settings::AudioSettings>(
			{.music_volume = 0.25F, .effects_volume = 0.5F, .music_muted = true, .effects_muted = false}
		);
		first.World().set<VideoSettings>({.fullscreen = true, .brightness = 0.9F, .fps_cap = 144});
	}

	const auto second = Make();
	second.RegisterVideo();
	settings::LoadSettings(second.World(), kSlot);

	const auto& audio = second.World().get<settings::AudioSettings>();
	EXPECT_FLOAT_EQ(audio.music_volume, 0.25F);
	EXPECT_FLOAT_EQ(audio.effects_volume, 0.5F);
	EXPECT_TRUE(audio.music_muted);
	EXPECT_FALSE(audio.effects_muted);
	const auto& video = second.World().get<VideoSettings>();
	EXPECT_TRUE(video.fullscreen);
	EXPECT_FLOAT_EQ(video.brightness, 0.9F);
	EXPECT_EQ(video.fps_cap, 144);
	EXPECT_TRUE(*second.fullscreenState) << "loading applies each section";
}

TEST_F(SettingsTest, ASectionRegisteredAfterLoadingStillGetsItsSavedValues) {
	const auto w = Make();
	w.WriteSlot(R"({"video": {"fullscreen": true, "fps_cap": 90}})");
	settings::LoadSettings(w.World(), kSlot);

	w.RegisterVideo();

	EXPECT_TRUE(w.World().get<VideoSettings>().fullscreen);
	EXPECT_EQ(w.World().get<VideoSettings>().fps_cap, 90);
	EXPECT_TRUE(*w.fullscreenState) << "registering applies the section";
}

TEST_F(SettingsTest, SavingKeepsTheSectionsNothingRegistered) {
	const auto w = Make();
	w.WriteSlot(R"({"controls": {"invert_y": true}})");
	settings::LoadSettings(w.World(), kSlot);

	w.World().set<settings::AudioSettings>({.music_volume = 0.3F});

	const auto slot = w.Slot();
	EXPECT_EQ(slot.at("controls"), nlohmann::json({{"invert_y", true}}));
	EXPECT_FLOAT_EQ(slot.at("audio").at("music_volume").get<float>(), 0.3F);
}

TEST_F(SettingsTest, FieldsOfOtherTypesAreNotSaved) {
	const auto w = Make();
	w.RegisterVideo();
	settings::LoadSettings(w.World(), kSlot);

	w.World().set<VideoSettings>({.preset = "low"});

	EXPECT_FALSE(w.Slot().at("video").contains("preset"));
}

TEST_F(SettingsTest, AMissingSlotGivesTheDefaults) {
	const auto w = Make();
	w.RegisterVideo();
	settings::LoadSettings(w.World(), kSlot);

	const auto& audio = w.World().get<settings::AudioSettings>();
	EXPECT_FLOAT_EQ(audio.music_volume, 0.7F);
	EXPECT_FLOAT_EQ(audio.effects_volume, 0.8F);
	EXPECT_FALSE(audio.music_muted);
	EXPECT_FALSE(audio.effects_muted);
	EXPECT_FALSE(w.World().get<VideoSettings>().fullscreen);
	EXPECT_EQ(w.World().get<VideoSettings>().fps_cap, 60);
}

TEST_F(SettingsTest, ABadSlotKeepsTheDefaultsWithoutThrowing) {
	const std::vector<std::string> bad = {
		"not json at all",
		"[1, 2, 3]",
		R"({"audio": "loud", "video": 7})",
		R"({"audio": {"music_volume": "high", "effects_muted": 3}, "video": {"fullscreen": "yes", "fps_cap": 1.5}})",
	};
	for (const auto& text : bad) {
		const auto w = Make();
		w.RegisterVideo();
		w.WriteSlot(text);

		EXPECT_NO_THROW(settings::LoadSettings(w.World(), kSlot)) << text;

		const auto& audio = w.World().get<settings::AudioSettings>();
		EXPECT_FLOAT_EQ(audio.music_volume, 0.7F) << text;
		EXPECT_FALSE(audio.effects_muted) << text;
		EXPECT_FALSE(w.World().get<VideoSettings>().fullscreen) << text;
		EXPECT_EQ(w.World().get<VideoSettings>().fps_cap, 60) << text;
	}
}

TEST_F(SettingsTest, SavedNumbersAreClampedToTheirRange) {
	const auto w = Make();
	w.RegisterVideo();
	w.WriteSlot(
		R"({"audio": {"music_volume": 4.0, "effects_volume": -2.0}, "video": {"brightness": 0.0, "fps_cap": 1000}})"
	);
	settings::LoadSettings(w.World(), kSlot);

	EXPECT_FLOAT_EQ(w.World().get<settings::AudioSettings>().music_volume, 1.0F);
	EXPECT_FLOAT_EQ(w.World().get<settings::AudioSettings>().effects_volume, 0.0F);
	EXPECT_FLOAT_EQ(w.World().get<VideoSettings>().brightness, 0.2F);
	EXPECT_EQ(w.World().get<VideoSettings>().fps_cap, 240);
}

TEST_F(SettingsTest, EachChangeIsAppliedAndSaved) {
	const auto w = Make();
	w.RegisterVideo();
	settings::LoadSettings(w.World(), kSlot);
	const int before = *w.writes;

	w.World().set<settings::AudioSettings>({.music_volume = 0.1F, .effects_volume = 0.4F, .effects_muted = true});
	w.World().get_mut<VideoSettings>().fullscreen = true;
	w.World().modified<VideoSettings>();

	EXPECT_EQ(*w.writes - before, 2);
	EXPECT_FLOAT_EQ(w.World().get<engine::audio::AudioMix>().music_gain, 0.1F);
	EXPECT_FLOAT_EQ(w.World().get<engine::audio::AudioMix>().effects_gain, 0.0F) << "a muted channel's gain is 0";
	EXPECT_TRUE(*w.fullscreenState);
	EXPECT_TRUE(w.Slot().at("video").at("fullscreen").get<bool>());
}

TEST_F(SettingsTest, MusicPlaysAtItsOwnVolumeTimesTheMusicSetting) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);
	w.World().set<settings::AudioSettings>({.music_volume = 0.5F});
	const auto track = w.World()
						   .entity()
						   .set<engine::audio::Music>({.volume = 0.5F})
						   .add<engine::audio::UseMusic>(engine::assets::LoadMusic(w.World(), "theme.ogg"));
	const int handle = engine::audio::MusicHandleOf(track);
	ASSERT_GE(handle, 0);

	engine::fixed_step::RunFrame(w.World(), kDt);
	EXPECT_FLOAT_EQ(w.musicVolumes->at(handle), 0.25F);
	EXPECT_FLOAT_EQ(track.get<engine::audio::Music>().volume, 0.5F) << "the track keeps its own level";

	w.World().set<settings::AudioSettings>({.music_volume = 0.5F, .music_muted = true});
	engine::fixed_step::RunFrame(w.World(), kDt);
	EXPECT_FLOAT_EQ(w.musicVolumes->at(handle), 0.0F);
}

TEST_F(SettingsTest, MusicFollowsTheSettingWhilePaused) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);
	const auto track = w.World().entity().set<engine::audio::Music>({}).add<engine::audio::UseMusic>(
		engine::assets::LoadMusic(w.World(), "theme.ogg")
	);
	w.World().add<engine::scene::Paused>();

	w.World().set<settings::AudioSettings>({.music_volume = 0.3F});
	engine::fixed_step::RunFrame(w.World(), kDt);

	EXPECT_FLOAT_EQ(w.musicVolumes->at(engine::audio::MusicHandleOf(track)), 0.3F);
}

TEST_F(SettingsTest, SoundEffectsPlayAtTheEffectsSetting) {
	const auto w = Make();
	w.WriteSlot(R"({"audio": {"effects_volume": 0.6}})");
	settings::LoadSettings(w.World(), kSlot);
	const auto sfx = w.World().entity().set<engine::audio::SoundEffect>({}).add<engine::audio::UseSound>(
		engine::assets::LoadSound(w.World(), "hit.wav")
	);
	const int handle = engine::audio::SoundHandleOf(sfx);
	ASSERT_GE(handle, 0);

	sfx.get_mut<engine::audio::SoundEffect>().Fire();
	engine::fixed_step::RunFrame(w.World(), kDt);
	ASSERT_EQ(w.plays->size(), 1U);
	EXPECT_FLOAT_EQ(w.soundVolumes->at(handle), 0.6F);

	w.World().set<settings::AudioSettings>({.effects_volume = 0.6F, .effects_muted = true});
	EXPECT_TRUE(engine::audio::PlaySound(w.World(), handle));
	EXPECT_FLOAT_EQ(w.soundVolumes->at(handle), 0.0F);
}

TEST_F(SettingsTest, TheSettingsModalListsEverySectionAndDrivesIt) {
	const auto w = Make();
	w.RegisterVideo();
	settings::LoadSettings(w.World(), kSlot);
	const auto root = w.World().entity("Root");

	const auto modal = settings::BuildSettingsModal(w.World(), root, 1280.0F, 720.0F);
	EXPECT_FALSE(modal.get<engine::ui::Modal>().open);

	const auto music = modal.lookup("audio_music_volume");
	ASSERT_TRUE(music.is_valid());
	EXPECT_FLOAT_EQ(music.get<engine::ui::Slider>().value, 0.7F) << "built at the current value";
	music.get<engine::ui::Slider>().on_change(0.1F);
	EXPECT_FLOAT_EQ(w.World().get<settings::AudioSettings>().music_volume, 0.1F);
	EXPECT_FLOAT_EQ(w.World().get<engine::audio::AudioMix>().music_gain, 0.1F);
	EXPECT_FLOAT_EQ(w.Slot().at("audio").at("music_volume").get<float>(), 0.1F);

	const auto brightness = modal.lookup("video_brightness");
	ASSERT_TRUE(brightness.is_valid());
	EXPECT_FLOAT_EQ(brightness.get<engine::ui::Slider>().min, 0.2F) << "the slider spans the field's range";

	const auto fullscreen = modal.lookup("video_fullscreen");
	ASSERT_TRUE(fullscreen.is_valid());
	fullscreen.get<engine::ui::Checkbox>().on_change(true);
	EXPECT_TRUE(w.World().get<VideoSettings>().fullscreen);
	EXPECT_TRUE(*w.fullscreenState);

	EXPECT_FALSE(modal.lookup("video_fps_cap").is_valid()) << "int fields are saved but not shown";
	EXPECT_FALSE(modal.lookup("video_preset").is_valid());

	modal.get_mut<engine::ui::Modal>().open = true;
	modal.lookup("SettingsBackButton").get<engine::ui::OnClick>().callback(modal);
	EXPECT_FALSE(modal.get<engine::ui::Modal>().open);
}

TEST(SettingLabel, TurnsSnakeCaseIntoALabel) {
	EXPECT_EQ(settings::SettingLabel("music_volume"), "Music volume");
	EXPECT_EQ(settings::SettingLabel("audio"), "Audio");
	EXPECT_EQ(settings::SettingLabel(""), "");
}

} // namespace
