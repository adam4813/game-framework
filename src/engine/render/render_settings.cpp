#include "render_settings.hpp"

#include <filesystem>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "engine/core/json_util.hpp"

namespace engine::render {

namespace {

constexpr int32_t kSingleSample = 1;
constexpr int32_t kMultiSample = 4;

} // namespace

uint32_t MsaaSamples(const int32_t requested) {
	return requested == kSingleSample ? kSingleSample : kMultiSample;
}

RenderSettings ParseRenderSettings(const nlohmann::json& doc) {
	RenderSettings settings;
	for (const auto& [key, value] : doc.items()) {
		if (key != "msaa_samples") {
			spdlog::warn("[render] {}: unknown setting '{}'", kRenderSettingsFile, key);
			continue;
		}
		const int32_t samples = value.is_number_integer() ? value.get<int32_t>() : 0;
		if (samples != kSingleSample && samples != kMultiSample) {
			spdlog::warn("[render] {}: msaa_samples is 1 or 4, not {}; drawing with 4", kRenderSettingsFile, value.dump());
			continue;
		}
		settings.msaa_samples = samples;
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
