#include "shadow_views.hpp"

#include <algorithm>
#include <cmath>
#include <future>

#include <glm/gtc/matrix_transform.hpp>

#include "render_passes.hpp"

namespace engine::render {

namespace {

// Past this |y| a light's direction is too close to the world's up to build its axes from.
constexpr float kSteepLight = 0.99F;

// How much of a cascade's far end comes from the logarithmic split, the rest from the even one.
constexpr float kLogSplit = 0.7F;

// Texels the shadow filter reaches from its center (shadows.wgsl's kFilterReach).
constexpr uint32_t kFilterReach = 3;
// Texels a lookup can land outside a light's cone: the filter's reach, and the normal offset's rounded up.
constexpr uint32_t kTileBorder = kFilterReach + 2;

// A run of the camera's view depth, in meters from the eye.
struct Slice {
	float begin{0.0F};
	float end{0.0F};
};

// The smallest sphere around what `camera` sees of `slice`. Its size depends on the projection only, never on where the
// camera is or looks.
DrawBounds SliceBounds(const View& camera, const Slice slice) {
	// Half the view's width and height: at 1 m for a perspective view, everywhere for an orthographic one.
	const glm::vec2 half{1.0F / camera.proj[0][0], 1.0F / camera.proj[1][1]};
	const float spread = glm::dot(half, half);
	const bool orthographic = camera.projection == Projection::Orthographic;
	const float middle = (slice.begin + slice.end) * 0.5F;
	// A wide perspective slice is bounded by its far corners alone, so its center stops at the far end.
	const float depth = orthographic ? middle : std::min(middle * (1.0F + spread), slice.end);
	// Squared distance from the view's axis to a far corner.
	const float corner = orthographic ? spread : spread * slice.end * slice.end;
	const ViewEye eye = EyeOf(camera);
	return {
		.center = eye.position + eye.forward * depth,
		.radius = std::sqrt((slice.end - depth) * (slice.end - depth) + corner),
	};
}

// An up vector for a view along `direction` (unit length).
glm::vec3 UpFor(const glm::vec3 direction) {
	return std::abs(direction.y) > kSteepLight ? glm::vec3{0.0F, 0.0F, 1.0F} : glm::vec3{0.0F, 1.0F, 0.0F};
}

// World to light space, about the world's origin: the light shines along -z, so a greater z is nearer the light.
glm::mat4 LightSpace(const glm::vec3 light_direction) {
	const glm::vec3 direction = glm::normalize(light_direction);
	return glm::lookAt(glm::vec3(0.0F), direction, UpFor(direction));
}

// A square map of `size` texels a side over `covered`, seen from the light.
ShadowView FitView(const RenderFrame& frame, const glm::mat4& light, const DrawBounds& covered, const uint32_t size) {
	// The map's center moves by whole texels, so a still caster always lands on the same ones. A texel to spare holds
	// the sphere wherever in its texel its own center is, and the filter's reach on each side keeps its taps inside.
	const float texel = 2.0F * covered.radius / static_cast<float>(size - 1 - 2 * kFilterReach);
	const float half = texel * static_cast<float>(size) * 0.5F;
	glm::vec3 center = light * glm::vec4(covered.center, 1.0F);
	center.x = std::round(center.x / texel) * texel;
	center.y = std::round(center.y / texel) * texel;

	// Pull the near plane toward the light until it takes in every caster above the covered square.
	float top = center.z + covered.radius;
	const glm::mat3 turn(light); // light space shares the world's origin
	for (const DrawItem& item : frame.draws) {
		if (!CastsShadow(frame, item)) continue;
		const glm::vec3 caster = turn * item.bounds.center;
		const float radius = item.bounds.radius * kCullMargin;
		if (std::abs(caster.x - center.x) > half + radius || std::abs(caster.y - center.y) > half + radius) continue;
		top = std::max(top, caster.z + radius);
	}

	const float near_plane = -top;
	const float far_plane = -(center.z - covered.radius);
	// The offset is a matrix of its own, so rounding never changes the scale from one place to the next.
	const glm::mat4 centered = glm::translate(glm::mat4(1.0F), {-center.x, -center.y, 0.0F}) * light;
	ShadowView view{.texel = texel, .depth = (far_plane - near_plane) / half};
	// The planes swapped reverse the depth.
	view.view_proj = glm::orthoRH_ZO(-half, half, -half, half, far_plane, near_plane) * centered;
	view.frustum.FromViewProj(glm::orthoRH_NO(-half, half, -half, half, near_plane, far_plane) * centered);
	return view;
}

void CollectCastersOf(const RenderFrame& frame, const ShadowView& view, std::vector<uint32_t>& out) {
	out.clear();
	for (uint32_t i = 0; i < frame.draws.size(); ++i) {
		const DrawItem& item = frame.draws[i];
		if (CastsShadow(frame, item)
			&& view.frustum.ContainsSphere(item.bounds.center, item.bounds.radius * kCullMargin))
			out.push_back(i);
	}
}

} // namespace

bool CastsShadow(const RenderFrame& frame, const DrawItem& item) {
	if ((item.flags & draw_flags::kCastsShadow) == 0U) return false;
	return item.part_material >= frame.materials.size() || frame.materials[item.part_material].fields.cast_shadow;
}

std::vector<float> CascadeSplits(const uint32_t count, const float reach) {
	std::vector<float> ends;
	for (uint32_t i = 1; i <= count; ++i) {
		const float part = static_cast<float>(i) / static_cast<float>(count);
		const float even = kClipNear + (reach - kClipNear) * part;
		const float logarithmic = kClipNear * std::pow(reach / kClipNear, part);
		ends.push_back(kLogSplit * logarithmic + (1.0F - kLogSplit) * even);
	}
	return ends;
}

std::vector<ShadowView> SunShadowViews(const RenderFrame& frame, const View& camera, const RenderLight& sun) {
	if (!sun.casts_shadows || sun.shadow_distance <= kClipNear) return {};
	const glm::mat4 light = LightSpace(sun.direction);
	std::vector<ShadowView> views;
	float begin = kClipNear;
	for (const float end : CascadeSplits(frame.settings.shadow_cascades, std::min(sun.shadow_distance, kClipFar))) {
		const DrawBounds covered = SliceBounds(camera, {.begin = begin, .end = end});
		views.push_back(FitView(frame, light, covered, frame.settings.shadow_map_size));
		begin = end;
	}
	return views;
}

ShadowView SpotShadowView(const RenderLight& light, const uint32_t size) {
	const auto texels = static_cast<float>(size);
	// The tile's half width at 1 m: the cone's fills all but the border.
	const float half = std::tan(glm::radians(light.cone.outer)) * texels / (texels - 2.0F * kTileBorder);
	const float near_plane = std::min(kLightNear, light.range * 0.5F);
	const float fov = 2.0F * std::atan(half);
	const glm::mat4 view = glm::lookAt(light.position, light.position + light.direction, UpFor(light.direction));
	ShadowView shadow{.texel = 2.0F * half / texels};
	// The planes swapped reverse the depth.
	shadow.view_proj = glm::perspectiveRH_ZO(fov, 1.0F, light.range, near_plane) * view;
	shadow.frustum.FromViewProj(glm::perspectiveRH_NO(fov, 1.0F, near_plane, light.range) * view);
	return shadow;
}

void CollectCasters(
	const RenderFrame& frame,
	const std::span<const ShadowView> views,
	std::vector<std::vector<uint32_t>>& casters
) {
	casters.resize(views.size());
	size_t jobs = 1;
	// Every jobs-th view from `first` on.
	const auto collect = [&](const size_t first) {
		for (size_t i = first; i < views.size(); i += jobs) {
			CollectCastersOf(frame, views[i], casters[i]);
		}
	};
#if !defined(__EMSCRIPTEN__)
	constexpr size_t kThreadedDraws = 4096; // with fewer, starting threads costs what they save
	constexpr size_t kMaxJobs = 8;
	std::vector<std::future<void>> threads; // each waits for its thread as it goes
	if (frame.draws.size() >= kThreadedDraws) {
		jobs = std::clamp<size_t>(views.size(), 1, kMaxJobs);
		for (size_t first = 1; first < jobs; ++first) {
			threads.push_back(std::async(std::launch::async, collect, first));
		}
	}
#endif
	collect(0);
}

} // namespace engine::render
