#include "render_settings.hpp"

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "engine/core/json_util.hpp"

namespace engine::render {

uint32_t MsaaSamples(const int32_t requested) { return requested == kMsaaOff ? kMsaaOff : kMsaaSamples; }

uint32_t ShadowCascades(const int32_t requested) {
	return static_cast<uint32_t>(std::clamp(requested, 1, kMaxShadowCascades));
}

uint32_t ShadowMapSize(const int32_t requested) {
	return static_cast<uint32_t>(std::clamp(requested, kMinShadowMapSize, kMaxShadowMapSize));
}

uint32_t ShadowAtlasSize(const int32_t requested) {
	return static_cast<uint32_t>(std::clamp(requested, kMinShadowAtlasSize, kMaxShadowAtlasSize));
}

uint32_t ShadowedLights(const int32_t requested) {
	return static_cast<uint32_t>(std::clamp(requested, 0, kMaxShadowedLights));
}

namespace {

// One whole-number setting of the config file. It accepts the values `drawn_as` leaves as they are.
struct SettingField {
	std::string_view name;
	int32_t RenderSettings::* value;
	uint32_t (*drawn_as)(int32_t requested);
	std::string range;
};

std::string Range(const int32_t least, const int32_t most) { return std::format("{} to {}", least, most); }
const std::array<SettingField, 5> kFields{{
	{"msaa_samples", &RenderSettings::msaa_samples, MsaaSamples, std::format("{} or {}", kMsaaOff, kMsaaSamples)},
	{"shadow_cascades", &RenderSettings::shadow_cascades, ShadowCascades, Range(1, kMaxShadowCascades)},
	{"shadow_map_size", &RenderSettings::shadow_map_size, ShadowMapSize, Range(kMinShadowMapSize, kMaxShadowMapSize)},
	{"shadow_atlas_size",
	 &RenderSettings::shadow_atlas_size,
	 ShadowAtlasSize,
	 Range(kMinShadowAtlasSize, kMaxShadowAtlasSize)},
	{"max_shadowed_lights", &RenderSettings::max_shadowed_lights, ShadowedLights, Range(0, kMaxShadowedLights)},
}};

} // namespace

RenderSettings ParseRenderSettings(const nlohmann::json& doc) {
	RenderSettings settings;
	for (const auto& [key, value] : doc.items()) {
		if (key == "depth_prepass") {
			if (value.is_boolean()) {
				settings.depth_prepass = value.get<bool>();
			}
			else {
				spdlog::warn("[render] {}: {} is true or false, not {}", kRenderSettingsFile, key, value.dump());
			}
			continue;
		}
		const auto field = std::ranges::find(kFields, key, &SettingField::name);
		if (field == kFields.end()) {
			spdlog::warn("[render] {}: unknown setting '{}'", kRenderSettingsFile, key);
			continue;
		}
		const int64_t requested = value.is_number_integer() ? value.get<int64_t>() : -1; // no field takes -1
		const auto narrowed = static_cast<int32_t>(requested);
		if (requested != narrowed || requested != int64_t{field->drawn_as(narrowed)}) {
			spdlog::warn(
				"[render] {}: {} is {}, not {}; drawing with {}",
				kRenderSettingsFile,
				field->name,
				field->range,
				value.dump(),
				settings.*field->value
			);
			continue;
		}
		settings.*field->value = narrowed;
	}
	return settings;
}

RenderSettings LoadRenderSettings(const std::string& asset_root) {
	const std::filesystem::path path = std::filesystem::path(asset_root) / kRenderSettingsFile;
	std::error_code error;
	if (!std::filesystem::exists(path, error)) return {};
	const auto doc = core::LoadJsonFile(path.string(), "render");
	if (!doc || !doc->is_object()) return {};
	return ParseRenderSettings(*doc);
}

} // namespace engine::render
