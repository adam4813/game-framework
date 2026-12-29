#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>

#include "engine/gfx/shaders/surface_pipeline_key.hpp"
#include "frustum.hpp"
#include "render_frame.hpp"

// The views the Renderer draws shadow maps from, worked out each Frame from the camera, the lights and the draws by pure
// functions (ADR 0014). They are never stored in the RenderFrame.
namespace engine::render {

// Pushes casters away from the light so a surface doesn't shadow itself: across a texel its depth differs from the one
// the map stored at the texel's center by up to its slope, plus rounding.
inline constexpr gfx::DepthBias kShadowBias{.constant = -512, .slope = -1.5F};

// How near a point or spot light a caster still shadows, in meters.
inline constexpr float kLightNear = 0.05F;

// One shadow map's viewpoint.
struct ShadowView {
	// World to clip space with reversed depth: what the map is drawn with and looked up by.
	glm::mat4 view_proj{1.0F};
	float texel{0.0F}; // a texel's side in meters; for a perspective view, at 1 m along its axis
	float depth{0.0F}; // from the near to the far plane, in half widths of the map; 0 for a perspective view
	// The volume the map holds, reaching toward the light far enough for every caster above it.
	Frustum frustum{};
	// The sphere casters have to touch as well: how far a point light's maps reach, the same for its six views, which
	// are then culled together. A radius of 0 is none.
	DrawBounds reach{.radius = 0.0F};
};

// The views a point light's shadows take, one each along +X, -X, +Y, -Y, +Z and -Z. shadows.wgsl's cube_face picks from
// them in this order.
inline constexpr uint32_t kCubeFaces = 6;

// Whether `item` casts a shadow: its entity's material and its part's material Asset both say so.
[[nodiscard]] bool CastsShadow(const RenderFrame& frame, const DrawItem& item);

// Whether a caster bounded by `bounds` may show in `view`'s map.
[[nodiscard]] bool CastsInto(const ShadowView& view, const DrawBounds& bounds);

// Where each of `count` cascades ends, in meters from the eye, the last at `reach`: between an even and a logarithmic
// split, so near ones are short and sharp.
[[nodiscard]] std::vector<float> CascadeSplits(uint32_t count, float reach);

// The views the directional light `sun` casts from: its cascades, one per layer of the cascade array, nearest first, as
// many and as large as the Frame's settings say. None when it casts no shadows. Together they cover what `camera` sees
// up to the light's shadow_distance. Each keeps its size and moves by whole texels as the camera moves and turns.
[[nodiscard]] std::vector<ShadowView>
SunShadowViews(const RenderFrame& frame, const View& camera, const RenderLight& sun);

// The view the spot light `light` casts from into a square tile of `size` texels a side: its cone, out to its range
// (or RenderLight::shadow_range, when farther), with a border as wide as a lookup reaches past the cone's edge.
[[nodiscard]] ShadowView SpotShadowView(const RenderLight& light, uint32_t size);

// The view the point light `light` casts from through cube face `face` into a square tile of `size` texels a side: 90
// degrees across and as far out as a spot light's, with a border that holds what a lookup at the face's edge
// reaches of the next one.
[[nodiscard]] ShadowView PointShadowView(const RenderLight& light, uint32_t face, uint32_t size);

// Replaces casters[i] with the Frame's draws that cast a shadow into views[i], as indices into RenderFrame::draws in
// Frame order: translucent ones too, and ones no camera sees. Neighbors with the same reach are culled together. In a
// large Frame the views are spread over up to 8 threads (std::async), except on the web, whose build has none.
void CollectCasters(
	const RenderFrame& frame,
	std::span<const ShadowView> views,
	std::vector<std::vector<uint32_t>>& casters
);

} // namespace engine::render
