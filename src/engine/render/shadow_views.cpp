#include "shadow_views.hpp"

#include <algorithm>
#include <cmath>

#include <glm/gtc/matrix_transform.hpp>

#include "render_passes.hpp"

namespace engine::render {

namespace {

// Past this |y| a light's direction is too close to the world's up to build its axes from.
constexpr float kSteepLight = 0.99F;

// The smallest sphere around what `camera` sees between kClipNear and `reach` meters. Its size depends on the
// projection only, never on where the camera looks.
DrawBounds SliceBounds(const View& camera, const float reach) {
	// Half the view's width and height: at 1 m for a perspective view, everywhere for an orthographic one.
	const glm::vec2 half{1.0F / camera.proj[0][0], 1.0F / camera.proj[1][1]};
	const float spread = glm::dot(half, half);
	const bool orthographic = camera.projection == Projection::Orthographic;
	const float middle = (kClipNear + reach) * 0.5F;
	// A wide perspective slice is bounded by its far corners alone, so its center stops at the far plane.
	const float depth = orthographic ? middle : std::min(middle * (1.0F + spread), reach);
	const float corner =
		orthographic ? spread : spread * reach * reach; // squared distance from the axis to a far corner
	const ViewEye eye = EyeOf(camera);
	return {
		.center = eye.position + eye.forward * depth,
		.radius = std::sqrt((reach - depth) * (reach - depth) + corner),
	};
}

} // namespace

bool CastsShadow(const RenderFrame& frame, const DrawItem& item) {
	if ((item.flags & draw_flags::kCastsShadow) == 0U) return false;
	return item.part_material >= frame.materials.size() || frame.materials[item.part_material].fields.cast_shadow;
}

std::vector<ShadowView> SunShadowViews(const RenderFrame& frame, const View& camera, const RenderLight& sun) {
	if (!sun.casts_shadows) return {};
	const DrawBounds covered = SliceBounds(camera, kSunShadowDistance);
	const glm::vec3 direction = glm::normalize(sun.direction);
	const glm::vec3 up =
		std::abs(direction.y) > kSteepLight ? glm::vec3{0.0F, 0.0F, 1.0F} : glm::vec3{0.0F, 1.0F, 0.0F};
	// Light space: the sun shines along -z, so a greater z is nearer the light.
	const glm::mat4 light = glm::lookAt(glm::vec3(0.0F), direction, up);
	const glm::vec3 center = light * glm::vec4(covered.center, 1.0F);

	// Pull the near plane toward the light until it takes in every caster above the covered square.
	float top = center.z + covered.radius;
	for (const DrawItem& item : frame.draws) {
		if (!CastsShadow(frame, item)) continue;
		const glm::vec3 caster = light * glm::vec4(item.bounds.center, 1.0F);
		const float radius = item.bounds.radius * kCullMargin;
		const float reach = covered.radius + radius;
		if (std::abs(caster.x - center.x) > reach || std::abs(caster.y - center.y) > reach) continue;
		top = std::max(top, caster.z + radius);
	}

	const glm::vec2 low = glm::vec2(center) - covered.radius;
	const glm::vec2 high = glm::vec2(center) + covered.radius;
	const float near_plane = -top;
	const float far_plane = -(center.z - covered.radius);
	ShadowView view;
	// The planes swapped reverse the depth.
	view.view_proj = glm::orthoRH_ZO(low.x, high.x, low.y, high.y, far_plane, near_plane) * light;
	view.frustum.FromViewProj(glm::orthoRH_NO(low.x, high.x, low.y, high.y, near_plane, far_plane) * light);
	return {view};
}

void CollectCasters(const RenderFrame& frame, const ShadowView& view, std::vector<uint32_t>& out) {
	out.clear();
	for (uint32_t i = 0; i < frame.draws.size(); ++i) {
		const DrawItem& item = frame.draws[i];
		if (CastsShadow(frame, item)
			&& view.frustum.ContainsSphere(item.bounds.center, item.bounds.radius * kCullMargin))
			out.push_back(i);
	}
}

} // namespace engine::render
