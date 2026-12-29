#pragma once

#include <cstdint>
#include <string>

#include <nlohmann/json_fwd.hpp>

namespace engine::render {

// The MSAA sample counts every WebGPU device supports: off, and the default.
inline constexpr int32_t kMsaaOff = 1;
inline constexpr int32_t kMsaaSamples = 4;

// The sun's cascades: 1 to kMaxShadowCascades.
inline constexpr int32_t kMaxShadowCascades = 4;
// Texels along each side of a cascade's shadow map: the range, and the default (smaller on the web, for its memory).
inline constexpr int32_t kMinShadowMapSize = 256;
inline constexpr int32_t kMaxShadowMapSize = 4096;
#if defined(__EMSCRIPTEN__)
inline constexpr int32_t kDefaultShadowMapSize = 1024;
inline constexpr int32_t kDefaultShadowAtlasSize = 2048;
#else
inline constexpr int32_t kDefaultShadowMapSize = 2048;
inline constexpr int32_t kDefaultShadowAtlasSize = 4096;
#endif
// Texels along each side of the shadow atlas. The most is the largest texture every WebGPU device takes.
inline constexpr int32_t kMinShadowAtlasSize = 1024;
inline constexpr int32_t kMaxShadowAtlasSize = 8192;
// The most local lights with shadows at once: as many as fit the atlas with 6 tiles each (shadow_atlas.hpp).
inline constexpr int32_t kMaxShadowedLights = 16;

// Singleton, reflected: the game's render quality, one setting for the whole game (not per level). Set it in code
// (`world.set<RenderSettings>(...)`), in the game's config/render.json (kRenderSettingsFile, read when the render
// module starts), or live in the debug UI's System Stats panel. Extraction copies it into RenderFrame::settings each
// Frame. The Renderer rebuilds its targets and re-derives its pipeline warm-up when it changes.
struct RenderSettings {
	// MSAA samples per pixel of the 3D targets: 1 (off) or 4. Any other value draws with 4.
	int32_t msaa_samples{kMsaaSamples};
	// Shadow maps the directional light's shadows are split over, by distance from the camera: more keep near shadows
	// sharp, and each draws its casters again. 1 to kMaxShadowCascades; a value outside is clamped.
	int32_t shadow_cascades{kMaxShadowCascades};
	// Texels along each side of one, kMinShadowMapSize to kMaxShadowMapSize; a value outside is clamped.
	int32_t shadow_map_size{kDefaultShadowMapSize};
	// Texels along each side of the texture the point and spot lights' shadow maps share, kMinShadowAtlasSize to
	// kMaxShadowAtlasSize; a value outside is clamped. It is made when the first one casts.
	int32_t shadow_atlas_size{kDefaultShadowAtlasSize};
	// How many point and spot lights cast shadows at once, the most important in view, each counting once: 0 (none) to
	// kMaxShadowedLights; a value outside is clamped.
	int32_t max_shadowed_lights{8};
	// Draw every opaque surface's depth first, then shade only what shows. Off: measured, it costs more than the hidden
	// shading it saves (render README, "Render settings").
	bool depth_prepass{false};
};

// The game's render settings file, under its asset root: an object of RenderSettings' fields, each optional.
inline constexpr auto kRenderSettingsFile = "config/render.json";

// The sample count `requested` draws with: 1 or 4, the counts every WebGPU device supports.
[[nodiscard]] uint32_t MsaaSamples(int32_t requested);

// What a shadow setting of `requested` draws with: clamped to its range.
[[nodiscard]] uint32_t ShadowCascades(int32_t requested);
[[nodiscard]] uint32_t ShadowMapSize(int32_t requested);
[[nodiscard]] uint32_t ShadowAtlasSize(int32_t requested);
[[nodiscard]] uint32_t ShadowedLights(int32_t requested);

// RenderSettings from a config document, defaults for the fields it leaves out. A value outside its field's range is
// logged and replaced by the default; an unknown field is logged.
[[nodiscard]] RenderSettings ParseRenderSettings(const nlohmann::json& doc);

// Reads `<asset_root>/config/render.json`: defaults when there's no file, and when it doesn't parse (logged).
[[nodiscard]] RenderSettings LoadRenderSettings(const std::string& asset_root);

} // namespace engine::render
