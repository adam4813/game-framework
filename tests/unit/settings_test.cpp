#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

namespace {

namespace settings = engine::settings;

constexpr std::string_view kSlot = "test_settings";

// A headless platform that loads every sound as a fresh handle and records the volume and fullscreen it was given.
class RecordingPlatform final : public engine::platform::HeadlessPlatform {
public:
	explicit RecordingPlatform(const std::filesystem::path& saveDir) : HeadlessPlatform(".", saveDir) {}

	int LoadSound(const std::string_view path) override {
		const auto [it, added] = handles->try_emplace(std::string{path}, static_cast<int>(handles->size()));
		return it->second;
	}
	void SetSoundVolume(const int handle, const float volume) override { (*volumes)[handle] = volume; }
	void SetFullscreen(const bool fullscreen) override { *fullscreenState = fullscreen; }
	void WriteSave(const std::string_view name, const std::string_view data) override {
		HeadlessPlatform::WriteSave(name, data);
		++*writes;
	}

	std::shared_ptr<std::map<std::string, int>> handles = std::make_shared<std::map<std::string, int>>();
	std::shared_ptr<std::map<int, float>> volumes = std::make_shared<std::map<int, float>>();
	std::shared_ptr<bool> fullscreenState = std::make_shared<bool>(false);
	std::shared_ptr<int> writes = std::make_shared<int>(0);
};

// An engine world over a RecordingPlatform whose save slots live in a directory of its own.
struct SettingsWorld {
	std::filesystem::path saveDir;
	std::shared_ptr<std::map<int, float>> volumes;
	std::shared_ptr<bool> fullscreenState;
	std::shared_ptr<int> writes;
	std::unique_ptr<engine::EngineContext> ctx;

	explicit SettingsWorld(std::filesystem::path dir) : saveDir(std::move(dir)) {
		auto platform = std::make_unique<RecordingPlatform>(saveDir);
		volumes = platform->volumes;
		fullscreenState = platform->fullscreenState;
		writes = platform->writes;
		ctx = std::make_unique<engine::EngineContext>(std::move(platform));
		ctx->GetModuleRegistry().Import(*ctx->GetWorld(), {"settings"});
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
	[[nodiscard]] engine::platform::Platform& Platform() const {
		return *World().get<engine::platform::PlatformRef>().ptr;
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

TEST_F(SettingsTest, SettingsRoundTripThroughASaveSlot) {
	{
		const auto first = Make();
		settings::LoadSettings(first.World(), kSlot);
		settings::SetAudioSettings(
			first.World(),
			{.music_volume = 0.25F, .sfx_volume = 0.5F, .music_muted = true, .sfx_muted = false}
		);
		settings::SetDisplaySettings(first.World(), {.fullscreen = true});
	}

	const auto second = Make();
	settings::LoadSettings(second.World(), kSlot);

	const auto& audio = second.World().get<settings::AudioSettings>();
	EXPECT_FLOAT_EQ(audio.music_volume, 0.25F);
	EXPECT_FLOAT_EQ(audio.sfx_volume, 0.5F);
	EXPECT_TRUE(audio.music_muted);
	EXPECT_FALSE(audio.sfx_muted);
	EXPECT_TRUE(second.World().get<settings::DisplaySettings>().fullscreen);
	EXPECT_TRUE(*second.fullscreenState) << "loading applies fullscreen to the window";
}

TEST_F(SettingsTest, AMissingSlotGivesTheDefaults) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);

	const settings::AudioSettings defaults;
	const auto& audio = w.World().get<settings::AudioSettings>();
	EXPECT_FLOAT_EQ(audio.music_volume, defaults.music_volume);
	EXPECT_FLOAT_EQ(audio.sfx_volume, defaults.sfx_volume);
	EXPECT_FALSE(w.World().get<settings::DisplaySettings>().fullscreen);
}

TEST_F(SettingsTest, ABadSlotGivesTheDefaultsWithoutThrowing) {
	const std::vector<std::string> bad = {
		"not json at all",
		"[1, 2, 3]",
		R"({"audio": "loud", "display": 7})",
		R"({"audio": {"music_volume": "high", "sfx_muted": 3}, "display": {"fullscreen": "yes"}})",
	};
	const settings::AudioSettings defaults;
	for (const auto& text : bad) {
		const auto w = Make();
		w.Platform().WriteSave(kSlot, text);

		EXPECT_NO_THROW(settings::LoadSettings(w.World(), kSlot)) << text;

		const auto& audio = w.World().get<settings::AudioSettings>();
		EXPECT_FLOAT_EQ(audio.music_volume, defaults.music_volume) << text;
		EXPECT_FLOAT_EQ(audio.sfx_volume, defaults.sfx_volume) << text;
		EXPECT_FALSE(audio.sfx_muted) << text;
		EXPECT_FALSE(w.World().get<settings::DisplaySettings>().fullscreen) << text;
	}
}

TEST_F(SettingsTest, SavedVolumesOutsideZeroToOneAreClamped) {
	const auto w = Make();
	w.Platform().WriteSave(kSlot, R"({"audio": {"music_volume": 4.0, "sfx_volume": -2.0}})");
	settings::LoadSettings(w.World(), kSlot);

	EXPECT_FLOAT_EQ(w.World().get<settings::AudioSettings>().music_volume, 1.0F);
	EXPECT_FLOAT_EQ(w.World().get<settings::AudioSettings>().sfx_volume, 0.0F);
}

TEST_F(SettingsTest, MusicFollowsTheSettingTimesItsLevel) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);
	settings::SetAudioSettings(w.World(), {.music_volume = 0.5F});
	const auto track = w.World().entity().set<engine::audio::Music>({}).set<settings::MusicLevel>({.volume = 0.5F});
	constexpr float dt = 1.0F / 60.0F;

	engine::fixed_step::RunFrame(w.World(), dt);
	EXPECT_FLOAT_EQ(track.get<engine::audio::Music>().volume, 0.25F);

	settings::SetAudioSettings(w.World(), {.music_volume = 0.5F, .music_muted = true});
	engine::fixed_step::RunFrame(w.World(), dt);
	EXPECT_FLOAT_EQ(track.get<engine::audio::Music>().volume, 0.0F);
}

TEST_F(SettingsTest, MusicFollowsTheSettingWhilePaused) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);
	const auto track = w.World().entity().set<engine::audio::Music>({}).set<settings::MusicLevel>({});
	w.World().add<engine::scene::Paused>();

	settings::SetAudioSettings(w.World(), {.music_volume = 0.3F});
	engine::fixed_step::RunFrame(w.World(), 1.0F / 60.0F);

	EXPECT_FLOAT_EQ(track.get<engine::audio::Music>().volume, 0.3F);
}

TEST_F(SettingsTest, SfxVolumeReachesEverySoundTheAssetCacheLoadsBeforeAndAfter) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);
	const int early = engine::assets::LoadSound(w.World(), "a.wav");

	settings::SetAudioSettings(w.World(), {.sfx_volume = 0.4F});
	const int late = engine::assets::LoadSound(w.World(), "b.wav");

	EXPECT_FLOAT_EQ(w.volumes->at(early), 0.4F) << "a sound loaded before the change";
	EXPECT_FLOAT_EQ(w.volumes->at(late), 0.4F) << "a sound loaded after it";

	settings::SetAudioSettings(w.World(), {.sfx_volume = 0.4F, .sfx_muted = true});
	EXPECT_FLOAT_EQ(w.volumes->at(early), 0.0F);
	EXPECT_FLOAT_EQ(w.volumes->at(late), 0.0F);
}

TEST_F(SettingsTest, ASoundEffectEntityLoadsAtTheSavedVolumeAndStillPlaysThroughPlaySound) {
	const auto w = Make();
	w.Platform().WriteSave(kSlot, R"({"audio": {"sfx_volume": 0.6}})");
	settings::LoadSettings(w.World(), kSlot);

	const auto sfx = w.World().entity().set<engine::audio::SoundEffect>({.path = "c.wav"});
	const int handle = sfx.get<engine::audio::SoundEffect>().handle;

	EXPECT_GE(handle, 0);
	EXPECT_FLOAT_EQ(w.volumes->at(handle), 0.6F);
	EXPECT_TRUE(engine::audio::PlaySound(w.World(), handle));
}

TEST_F(SettingsTest, EachChangeIsSaved) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);
	const int before = *w.writes;

	settings::SetAudioSettings(w.World(), {.music_volume = 0.1F});
	settings::SetDisplaySettings(w.World(), {.fullscreen = true});

	EXPECT_EQ(*w.writes - before, 2);
}

TEST_F(SettingsTest, TheSettingsModalBuildsClosedAndDrivesTheSettings) {
	const auto w = Make();
	settings::LoadSettings(w.World(), kSlot);
	const auto root = w.World().entity("Root");

	const auto modal = settings::BuildSettingsModal(w.World(), root, 1280.0F, 720.0F);

	EXPECT_FALSE(modal.get<engine::ui::Modal>().open);
	const auto slider = modal.lookup("MusicSlider");
	ASSERT_TRUE(slider.is_valid());
	slider.get<engine::ui::Slider>().on_change(0.1F);
	EXPECT_FLOAT_EQ(w.World().get<settings::AudioSettings>().music_volume, 0.1F);

	const auto mute = modal.lookup("SfxMute");
	ASSERT_TRUE(mute.is_valid());
	mute.get<engine::ui::Checkbox>().on_change(true);
	EXPECT_TRUE(w.World().get<settings::AudioSettings>().sfx_muted);

	modal.get_mut<engine::ui::Modal>().open = true;
	modal.lookup("SettingsBackButton").get<engine::ui::OnClick>().callback(modal);
	EXPECT_FALSE(modal.get<engine::ui::Modal>().open);
}

} // namespace
