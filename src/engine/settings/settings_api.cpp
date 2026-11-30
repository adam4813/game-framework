#include "settings_api.hpp"

#include <algorithm>
#include <string>

#include <nlohmann/json.hpp>

#include "engine/assets/assets.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/platform/platform.hpp"

namespace engine::settings {

namespace {

// Writes member `key` of `obj` into `out`, leaving `out` alone when it is missing or the wrong type.
void ReadFloat(const nlohmann::json& obj, const char* key, float& out) {
	if (const auto it = obj.find(key); it != obj.end() && it->is_number()) {
		out = std::clamp(it->get<float>(), 0.0F, 1.0F);
	}
}

void ReadBool(const nlohmann::json& obj, const char* key, bool& out) {
	if (const auto it = obj.find(key); it != obj.end() && it->is_boolean()) {
		out = it->get<bool>();
	}
}

void ApplyAudio(const flecs::world& world, const AudioSettings& settings) {
	assets::SetSoundGain(world, SfxGain(settings));
}

void ApplyDisplay(const flecs::world& world, const DisplaySettings& settings) {
	world.get<platform::PlatformRef>().ptr->SetFullscreen(settings.fullscreen);
}

void Save(const flecs::world& world) {
	const auto& audio = world.get<AudioSettings>();
	const nlohmann::json j{
		{"audio",
		 {{"music_volume", audio.music_volume},
		  {"sfx_volume", audio.sfx_volume},
		  {"music_muted", audio.music_muted},
		  {"sfx_muted", audio.sfx_muted}}},
		{"display", {{"fullscreen", world.get<DisplaySettings>().fullscreen}}},
	};
	world.get<platform::PlatformRef>().ptr->WriteSave(world.get<SettingsConfig>().slot, j.dump());
}

} // namespace

float MusicGain(const AudioSettings& settings) {
	return settings.music_muted ? 0.0F : settings.music_volume;
}

float SfxGain(const AudioSettings& settings) {
	return settings.sfx_muted ? 0.0F : settings.sfx_volume;
}

void LoadSettings(const flecs::world& world, const std::string_view slot) {
	world.set<SettingsConfig>({.slot = std::string{slot}});
	AudioSettings audio;
	DisplaySettings display;

	const std::string text = world.get<platform::PlatformRef>().ptr->ReadSave(slot);
	if (!text.empty()) {
		const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
		if (!j.is_object()) {
			ecs::Log(world).warn("[Settings] Save slot '{}' is not a JSON object; using the defaults", slot);
		}
		else {
			if (const auto it = j.find("audio"); it != j.end() && it->is_object()) {
				ReadFloat(*it, "music_volume", audio.music_volume);
				ReadFloat(*it, "sfx_volume", audio.sfx_volume);
				ReadBool(*it, "music_muted", audio.music_muted);
				ReadBool(*it, "sfx_muted", audio.sfx_muted);
			}
			if (const auto it = j.find("display"); it != j.end() && it->is_object()) {
				ReadBool(*it, "fullscreen", display.fullscreen);
			}
		}
	}

	world.set<AudioSettings>(audio);
	world.set<DisplaySettings>(display);
	ApplyAudio(world, audio);
	ApplyDisplay(world, display);
}

void SetAudioSettings(const flecs::world& world, const AudioSettings& settings) {
	world.set<AudioSettings>(settings);
	ApplyAudio(world, settings);
	Save(world);
}

void SetDisplaySettings(const flecs::world& world, const DisplaySettings& settings) {
	world.set<DisplaySettings>(settings);
	ApplyDisplay(world, settings);
	Save(world);
}

} // namespace engine::settings
