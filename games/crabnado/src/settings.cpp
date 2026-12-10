#include "settings.hpp"

#include <algorithm>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "engine/engine.hpp"

using namespace engine;

namespace crabnado {

namespace {

constexpr std::string_view kSaveSlot = "crabnado_settings";
constexpr std::string_view kDisplaySaveSlot = "crabnado_display";

float MusicGain(const AudioSettings& settings) {
	return settings.music_muted ? 0.0F : settings.music_volume;
}

float SfxGain(const AudioSettings& settings) {
	return settings.sfx_muted ? 0.0F : settings.sfx_volume;
}

// Sets the engine's mix, which scales every track and every sound played, the UI click included.
void ApplyAudioSettings(const flecs::world& world, const AudioSettings& settings) {
	world.set<audio::AudioMix>({.music_gain = MusicGain(settings), .effects_gain = SfxGain(settings)});
}

// The saved settings, or the defaults when the slot is missing or unreadable. Missing fields keep their default.
AudioSettings ReadSettings(const flecs::world& world) {
	AudioSettings settings;
	const std::string text = save::Read(world, kSaveSlot);
	if (text.empty()) {
		return settings;
	}
	const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
	if (!j.is_object()) {
		spdlog::warn("[Settings] Save slot '{}' is not a JSON object; using the defaults", kSaveSlot);
		return settings;
	}
	settings.music_volume = std::clamp(j.value("music_volume", settings.music_volume), 0.0F, 1.0F);
	settings.sfx_volume = std::clamp(j.value("sfx_volume", settings.sfx_volume), 0.0F, 1.0F);
	settings.music_muted = j.value("music_muted", settings.music_muted);
	settings.sfx_muted = j.value("sfx_muted", settings.sfx_muted);
	return settings;
}

void WriteSettings(const flecs::world& world, const AudioSettings& settings) {
	const nlohmann::json j{
		{"music_volume", settings.music_volume},
		{"sfx_volume", settings.sfx_volume},
		{"music_muted", settings.music_muted},
		{"sfx_muted", settings.sfx_muted},
	};
	save::Write(world, kSaveSlot, j.dump());
}

DisplaySettings ReadDisplaySettings(const flecs::world& world) {
	DisplaySettings settings;
	const std::string text = save::Read(world, kDisplaySaveSlot);
	if (text.empty()) {
		return settings;
	}
	const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
	if (!j.is_object()) {
		spdlog::warn("[Settings] Save slot '{}' is not a JSON object; using the defaults", kDisplaySaveSlot);
		return settings;
	}
	settings.fullscreen = j.value("fullscreen", settings.fullscreen);
	return settings;
}

} // namespace

void RegisterSettings(const flecs::world& world) {
	world.component<AudioSettings>()
		.member<float>("music_volume")
		.member<float>("sfx_volume")
		.member<bool>("music_muted")
		.member<bool>("sfx_muted");
	world.component<DisplaySettings>().member<bool>("fullscreen");

	const AudioSettings settings = ReadSettings(world);
	world.set<AudioSettings>(settings);
	ApplyAudioSettings(world, settings);

	const DisplaySettings display = ReadDisplaySettings(world);
	world.set<DisplaySettings>(display);
	world.get_mut<window::WindowSettings>().fullscreen = display.fullscreen;
}

void SetAudioSettings(const flecs::world& world, const AudioSettings& settings) {
	world.set<AudioSettings>(settings);
	ApplyAudioSettings(world, settings);
	WriteSettings(world, settings);
}

void SetDisplaySettings(const flecs::world& world, const DisplaySettings& settings) {
	world.set<DisplaySettings>(settings);
	world.get_mut<window::WindowSettings>().fullscreen = settings.fullscreen;
	save::Write(world, kDisplaySaveSlot, nlohmann::json{{"fullscreen", settings.fullscreen}}.dump());
}

} // namespace crabnado
