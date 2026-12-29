#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <flecs.h>

#include "engine/spatial/spatial.hpp"

#include "camera_projection.hpp"
#include "render_components.hpp"

// TODO(scripting): expose ScreenProjector to AngelScript so scripts can project 3D world
// positions to screen-space pixels (e.g. to place UI labels above entities). Register as a
// value type with Project(vec3) and ProjectPoint(vec3) methods (ScreenPoint as a value type too)
// and a CreateProjector(entity_handle) global.

namespace engine::render {

/// Where `entity`'s LookAt target is; nullopt when it has no target or the target has no WorldTransform.
[[nodiscard]] inline std::optional<glm::vec3> LookAtPoint(const flecs::entity entity) {
	if (const flecs::entity target = entity.target<LookAt>(); target) {
		if (const auto* target_wt = target.try_get<spatial::WorldTransform>(); target_wt != nullptr) {
			return target_wt->position;
		}
	}
	return std::nullopt;
}

/// The way `at` faces: its -Z axis, as long as its scale along it.
[[nodiscard]] inline glm::vec3 ForwardOf(const spatial::WorldTransform& at) { return -glm::vec3(at.matrix[2]); }

/// The point camera `camera` (whose WorldTransform is `eye`) aims at: its LookAt target's position, or one unit along
/// its own forward (-Z) when it has no target or the target has no WorldTransform.
[[nodiscard]] inline glm::vec3 CameraAim(const flecs::entity camera, const spatial::WorldTransform& eye) {
	return LookAtPoint(camera).value_or(eye.position + ForwardOf(eye));
}

/// The unit direction a light at `at` shines in: toward its LookAt target, else along its forward. A target at the
/// light's own position counts as none, and a scale of zero leaves the forward of its rotation.
[[nodiscard]] inline glm::vec3 LightDirection(const flecs::entity light, const spatial::WorldTransform& at) {
	const glm::vec3 to_target = LookAtPoint(light).value_or(at.position) - at.position;
	for (const glm::vec3 way : {to_target, ForwardOf(at), at.orientation * glm::vec3(0.0F, 0.0F, -1.0F)}) {
		const float length = glm::length(way);
		if (length > 0.0F && std::isfinite(length)) return way / length;
	}
	return {0.0F, 0.0F, -1.0F};
}

/// Where a world-space point lands on screen, as ScreenProjector::ProjectPoint gives it.
struct ScreenPoint {
	/// Pixels from the viewport's top-left corner. For a point behind the camera the position is not a projection:
	/// it sits on the viewport's border, and its bearing from the viewport center is the way the camera would have
	/// to turn to face the point. Use it only for that direction.
	glm::vec2 position{0.0F};
	/// The point is behind the camera, or exactly in its plane (clip.w <= 0).
	bool behind{false};
	/// The point is in front of the camera and inside [0, viewport_w] x [0, viewport_h]. Depth is not checked: a
	/// point nearer than the near plane or beyond the far plane still counts when its pixels are inside.
	bool on_screen{false};
};

/// Projects 3D world-space positions to 2D screen-space pixels.
///
/// Captures the view and projection matrices at construction time; safe to copy, move, and
/// call from any system without touching the ECS world again.
///
/// Usage:
///   auto projector = render::ScreenProjector::FromCamera(cam_entity, w, h);
///   glm::vec2 screen = projector.Project(world_pos);
///   render::ScreenPoint point = projector.ProjectPoint(world_pos); // keeps behind / on_screen
struct ScreenProjector {
	/// What Project returns for a point behind the camera.
	static constexpr glm::vec2 kBehindSentinel{-9999.0F, -9999.0F};

	/// Project a 3D world-space position to 2D screen-space pixels.
	/// Returns kBehindSentinel when the point is behind the camera (clip.w <= 0), which loses its direction. Use
	/// ProjectPoint when a point can be behind the camera or off the viewport.
	[[nodiscard]] glm::vec2 Project(const glm::vec3& world_pos) const {
		const ScreenPoint point = ProjectPoint(world_pos);
		return point.behind ? kBehindSentinel : point.position;
	}

	/// Project a 3D world-space position to screen space, keeping whether it is behind the camera and whether it
	/// lands inside the viewport. In front of the camera, the position equals Project's.
	[[nodiscard]] ScreenPoint ProjectPoint(const glm::vec3& world_pos) const {
		const glm::vec4 clip = view_proj * glm::vec4(world_pos, 1.0F);
		if (clip.w <= 0.0F) {
			// Dividing by a negative w would mirror the point through the center, so keep clip x/y undivided: their
			// signs already say which way to turn. Push the direction out to the viewport border. Directly behind,
			// any bearing will do, so point down (turn around).
			glm::vec2 dir{clip};
			const float extent = std::max(std::abs(dir.x), std::abs(dir.y));
			dir = extent > 1e-6F ? dir / extent : glm::vec2{0.0F, -1.0F};
			return {.position = NdcToPixels(dir), .behind = true, .on_screen = false};
		}
		const glm::vec2 position = NdcToPixels(glm::vec2(clip) / clip.w);
		const bool on_screen =
			position.x >= 0.0F && position.x <= viewport_w && position.y >= 0.0F && position.y <= viewport_h;
		return {.position = position, .behind = false, .on_screen = on_screen};
	}

	[[nodiscard]] static ScreenProjector Build(
		const Camera& cam,
		const spatial::WorldTransform& cam_wt,
		const glm::vec3 look_target,
		const float viewport_w,
		const float viewport_h
	) {
		const glm::mat4 view = glm::lookAt(cam_wt.position, look_target, cam.up);
		const glm::mat4 proj = BuildProjection(cam, cam.aspect_ratio);
		return ScreenProjector{.view_proj = proj * view, .viewport_w = viewport_w, .viewport_h = viewport_h};
	}

	/// Build a projector directly from a camera entity, resolving the LookAt target automatically.
	/// Falls back to the camera's own forward axis when no LookAt target is present.
	[[nodiscard]] static ScreenProjector
	FromCamera(const flecs::entity cam_e, const float viewport_w, const float viewport_h) {
		const auto& wt = cam_e.get<const spatial::WorldTransform>();
		return Build(cam_e.get<const Camera>(), wt, CameraAim(cam_e, wt), viewport_w, viewport_h);
	}

	glm::mat4 view_proj{1.0F};
	float viewport_w{1.0F};
	float viewport_h{1.0F};

private:
	/// Map normalized device coordinates (-1..1, +y up) to pixels (+y down).
	[[nodiscard]] glm::vec2 NdcToPixels(const glm::vec2 ndc) const {
		return {(ndc.x + 1.0F) * 0.5F * viewport_w, (1.0F - ndc.y) * 0.5F * viewport_h};
	}
};

} // namespace engine::render
