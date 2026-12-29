#pragma once

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "engine/gfx/shaders/surface_pipeline_key.hpp"
#include "frustum.hpp"
#include "render_frame.hpp"

// The views the Renderer draws shadow maps from, worked out each Frame from the camera, the lights and the draws by pure
// functions (ADR 0014). They are never stored in the RenderFrame.
namespace engine::render {

// How far from the camera sun shadows reach, in meters.
inline constexpr float kSunShadowDistance = 80.0F;
// Texels along each side of a sun shadow map.
inline constexpr uint32_t kSunShadowMapSize = 2048;
// Pushes casters away from the light so a surface doesn't shadow itself: across a texel its depth differs from the one
// the map stored at the texel's center by up to its slope, plus rounding.
inline constexpr gfx::DepthBias kShadowBias{.constant = -512, .slope = -1.5F};

// One shadow map's viewpoint.
struct ShadowView {
	// World to clip space with reversed depth: what the map is drawn with and looked up by.
	glm::mat4 view_proj{1.0F};
	// The volume the map holds, reaching toward the light far enough for every caster above it.
	Frustum frustum{};
};

// Whether `item` casts a shadow: its entity's material and its part's material Asset both say so.
[[nodiscard]] bool CastsShadow(const RenderFrame& frame, const DrawItem& item);

// The views the directional light `sun` casts from, one per layer of the cascade array in layer order; none when it
// casts no shadows. They cover what `camera` sees up to kSunShadowDistance.
[[nodiscard]] std::vector<ShadowView>
SunShadowViews(const RenderFrame& frame, const View& camera, const RenderLight& sun);

// Replaces `out` with the Frame's draws that cast a shadow into `view`, as indices into RenderFrame::draws in Frame
// order: translucent ones too, and ones no camera sees.
void CollectCasters(const RenderFrame& frame, const ShadowView& view, std::vector<uint32_t>& out);

} // namespace engine::render
