#pragma once

#include <cstdint>
#include <string>

#include <nlohmann/json_fwd.hpp>

namespace engine::render {

// The MSAA sample counts every WebGPU device supports: off, and the default.
inline constexpr int32_t kMsaaOff = 1;
inline constexpr int32_t kMsaaSamples = 4;

// Singleton, reflected: the game's render quality, one setting for the whole game (not per level). Set it in code
// (`world.set<RenderSettings>(...)`), in the game's config/render.json (kRenderSettingsFile, read when the render
// module starts), or live in the debug UI's System Stats panel. Extraction copies it into RenderFrame::settings each
// Frame. The WebGPU Renderer rebuilds its targets and re-derives its pipeline warm-up when it changes; the raylib
// Renderer ignores it.
struct RenderSettings {
	// MSAA samples per pixel of the 3D targets: 1 (off) or 4. Any other value draws with 4.
	int32_t msaa_samples{kMsaaSamples};
};

// The game's render settings file, under its asset root: an object of RenderSettings' fields, each optional.
inline constexpr auto kRenderSettingsFile = "config/render.json";

// The sample count `requested` draws with: 1 or 4, the counts every WebGPU device supports.
[[nodiscard]] uint32_t MsaaSamples(int32_t requested);

// RenderSettings from a config document, defaults for the fields it leaves out. A sample count other than 1 or 4 and
// an unknown field are logged and replaced by the default.
[[nodiscard]] RenderSettings ParseRenderSettings(const nlohmann::json& doc);

// Reads `<asset_root>/config/render.json`: defaults when there's no file, and when it doesn't parse (logged).
[[nodiscard]] RenderSettings LoadRenderSettings(const std::string& asset_root);

} // namespace engine::render
