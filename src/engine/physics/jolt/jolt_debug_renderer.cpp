#include "jolt_debug_renderer.hpp"

#include <cmath>
#include <numbers>
#include <optional>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace engine::physics {

#ifdef ENGINE_PHYSICS_DEBUG_RENDERER

namespace {

// Query colors: a cast's path up to its nearest hit, and a shape that hit or touched something; a miss (a whole path, a
// shape that touched nothing); the rest of a path past its hit; a hit-point marker or a touched body's bounds; and the
// surface normal.
constexpr core::Rgba kHitColor{.r = 80, .g = 255, .b = 80, .a = 255};
constexpr core::Rgba kMissColor{.r = 255, .g = 220, .b = 60, .a = 255};
constexpr core::Rgba kPastHitColor{.r = 120, .g = 120, .b = 120, .a = 255};
constexpr core::Rgba kTouchedColor{.r = 255, .g = 60, .b = 60, .a = 255};
constexpr core::Rgba kNormalColor{.r = 60, .g = 200, .b = 255, .a = 255};
// World-space sizes of the hit-point cross (half its arm) and the normal line.
constexpr float kHitMarkerHalfSize = 0.1F;
constexpr float kNormalLength = 0.5F;

glm::vec3 ToGlm(JPH::RVec3Arg v) {
	return {static_cast<float>(v.GetX()), static_cast<float>(v.GetY()), static_cast<float>(v.GetZ())};
}

core::Rgba ToRgba(const JPH::ColorArg c) { return {.r = c.r, .g = c.g, .b = c.b, .a = c.a}; }

// Segments in a full circle of a wireframe sphere or capsule. A multiple of 4, so a vertex lands on each axis.
constexpr int kCircleSegments = 24;

// A cast's path from `origin` to `end`: up to `stop` in green and on in gray when it hit, all in yellow on a miss.
void AppendPath(
	std::vector<render::Line3D>& out,
	const glm::vec3 origin,
	const glm::vec3 end,
	const std::optional<glm::vec3> stop
) {
	if (!stop) {
		out.push_back({.from = origin, .to = end, .color = kMissColor});
		return;
	}
	out.push_back({.from = origin, .to = *stop, .color = kHitColor});
	out.push_back({.from = *stop, .to = end, .color = kPastHitColor});
}

// A red cross at the hit point and the surface normal there.
void AppendHitMarker(std::vector<render::Line3D>& out, const RaycastResult& hit) {
	const glm::vec3 p = hit.hit_point;
	for (const glm::vec3 axis : {glm::vec3{1, 0, 0}, glm::vec3{0, 1, 0}, glm::vec3{0, 0, 1}}) {
		const glm::vec3 arm = axis * kHitMarkerHalfSize;
		out.push_back({.from = p - arm, .to = p + arm, .color = kTouchedColor});
	}
	out.push_back({.from = p, .to = p + hit.normal * kNormalLength, .color = kNormalColor});
}

// Where a shape sits and which way it faces, for drawing it.
struct Placement {
	glm::vec3 center{0.0F};
	glm::quat rotation{1.0F, 0.0F, 0.0F, 0.0F};

	[[nodiscard]] glm::vec3 ToWorld(const glm::vec3 local) const { return center + rotation * local; }
};

// An arc of `radius` around local point `offset`, in the plane of local axes `u` and `v`, from angle `from` (0 on `u`)
// to `to` in radians, in `segments` lines.
void AppendArc(
	std::vector<render::Line3D>& out,
	const Placement& at,
	const glm::vec3 offset,
	const glm::vec3 u,
	const glm::vec3 v,
	const float radius,
	const float from,
	const float to,
	const int segments,
	const core::Rgba color
) {
	const auto point = [&](const int i) {
		const float angle = from + (to - from) * static_cast<float>(i) / static_cast<float>(segments);
		return at.ToWorld(offset + radius * (std::cos(angle) * u + std::sin(angle) * v));
	};
	for (int i = 0; i < segments; ++i) {
		out.push_back({.from = point(i), .to = point(i + 1), .color = color});
	}
}

// The 12 edges of a box with local half extents `half`.
void AppendWireBox(
	std::vector<render::Line3D>& out,
	const Placement& at,
	const glm::vec3 half,
	const core::Rgba color
) {
	// Each edge joins a corner on the minimum side of one axis to the corner across that axis.
	for (int axis = 0; axis < 3; ++axis) {
		for (const float s : {-1.0F, 1.0F}) {
			for (const float t : {-1.0F, 1.0F}) {
				glm::vec3 from{};
				from[axis] = -half[axis];
				from[(axis + 1) % 3] = s * half[(axis + 1) % 3];
				from[(axis + 2) % 3] = t * half[(axis + 2) % 3];
				glm::vec3 to = from;
				to[axis] = half[axis];
				out.push_back({.from = at.ToWorld(from), .to = at.ToWorld(to), .color = color});
			}
		}
	}
}

// A query shape (a sphere, an upright capsule or a box) as wireframe lines.
void AppendWireShape(
	std::vector<render::Line3D>& out,
	const ShapeConfig& shape,
	const Placement& at,
	const core::Rgba color
) {
	constexpr glm::vec3 kX{1, 0, 0};
	constexpr glm::vec3 kY{0, 1, 0};
	constexpr glm::vec3 kZ{0, 0, 1};
	constexpr float kTurn = 2.0F * std::numbers::pi_v<float>;
	switch (shape.type) {
	case ShapeType::Sphere:
	{
		const float r = shape.sphere_radius;
		AppendArc(out, at, {}, kX, kY, r, 0.0F, kTurn, kCircleSegments, color);
		AppendArc(out, at, {}, kX, kZ, r, 0.0F, kTurn, kCircleSegments, color);
		AppendArc(out, at, {}, kY, kZ, r, 0.0F, kTurn, kCircleSegments, color);
		break;
	}
	case ShapeType::Capsule:
	{
		// Upright: the cylinder part runs along local Y, `capsule_height` long, capped by half spheres.
		const float r = shape.capsule_radius;
		const glm::vec3 top{0.0F, shape.capsule_height * 0.5F, 0.0F};
		constexpr float kHalfTurn = kTurn * 0.5F;
		constexpr int kHalfSegments = kCircleSegments / 2;
		AppendArc(out, at, top, kX, kZ, r, 0.0F, kTurn, kCircleSegments, color);
		AppendArc(out, at, -top, kX, kZ, r, 0.0F, kTurn, kCircleSegments, color);
		for (const glm::vec3 side : {kX, -kX, kZ, -kZ}) {
			out.push_back({.from = at.ToWorld(side * r - top), .to = at.ToWorld(side * r + top), .color = color});
		}
		for (const glm::vec3 across : {kX, kZ}) {
			AppendArc(out, at, top, across, kY, r, 0.0F, kHalfTurn, kHalfSegments, color);
			AppendArc(out, at, -top, across, kY, r, kHalfTurn, kTurn, kHalfSegments, color);
		}
		break;
	}
	case ShapeType::Box: AppendWireBox(out, at, shape.box_half_extents, color); break;
	default: break;
	}
}

} // namespace

JoltDebugRendererAdapter::JoltDebugRendererAdapter() { Initialize(); }

void JoltDebugRendererAdapter::DrawLine(JPH::RVec3Arg from, JPH::RVec3Arg to, const JPH::ColorArg color) {
	const std::scoped_lock lock(mutex_);
	if (!enabled_) return;
	body_lines_.push_back({.from = ToGlm(from), .to = ToGlm(to), .color = ToRgba(color)});
}

void JoltDebugRendererAdapter::DrawTriangle(
	JPH::RVec3Arg v1,
	JPH::RVec3Arg v2,
	JPH::RVec3Arg v3,
	const JPH::ColorArg color,
	ECastShadow /*cast_shadow*/
) {
	DrawLine(v1, v2, color);
	DrawLine(v2, v3, color);
	DrawLine(v3, v1, color);
}

void JoltDebugRendererAdapter::DrawText3D(
	JPH::RVec3Arg /*position*/,
	const std::string_view& /*text*/,
	const JPH::ColorArg /*color*/,
	float /*height*/
) {}

void JoltDebugRendererAdapter::SetEnabled(const bool enabled) {
	const std::scoped_lock lock(mutex_);
	enabled_ = enabled;
	if (!enabled) {
		body_lines_.clear();
		pending_queries_.clear();
		shown_queries_.clear();
	}
}

bool JoltDebugRendererAdapter::Enabled() const {
	const std::scoped_lock lock(mutex_);
	return enabled_;
}

void JoltDebugRendererAdapter::RecordRay(
	const glm::vec3 origin,
	const glm::vec3 end,
	const std::span<const RaycastResult> hits
) {
	const std::scoped_lock lock(mutex_);
	if (!enabled_) return;
	const auto stop = hits.empty() ? std::nullopt : std::optional{hits.front().hit_point};
	AppendPath(pending_queries_, origin, end, stop);
	for (const auto& hit : hits) {
		AppendHitMarker(pending_queries_, hit);
	}
}

void JoltDebugRendererAdapter::RecordShapeCast(
	const ShapeConfig& shape,
	const glm::vec3 origin,
	const glm::vec3 end,
	const std::optional<RaycastResult>& hit
) {
	const std::scoped_lock lock(mutex_);
	if (!enabled_) return;
	const glm::vec3 stop = hit ? origin + glm::normalize(end - origin) * hit->distance : end;
	const core::Rgba color = hit ? kHitColor : kMissColor;
	AppendPath(pending_queries_, origin, end, hit ? std::optional{stop} : std::nullopt);
	AppendWireShape(pending_queries_, shape, {.center = origin}, color);
	AppendWireShape(pending_queries_, shape, {.center = stop}, color);
	if (hit) AppendHitMarker(pending_queries_, *hit);
}

void JoltDebugRendererAdapter::RecordOverlap(
	const ShapeConfig& shape,
	const glm::vec3 center,
	const glm::quat& rotation,
	const std::span<const DebugBounds> touched
) {
	const std::scoped_lock lock(mutex_);
	if (!enabled_) return;
	AppendWireShape(
		pending_queries_,
		shape,
		{.center = center, .rotation = rotation},
		touched.empty() ? kMissColor : kHitColor
	);
	for (const auto& bounds : touched) {
		AppendWireBox(
			pending_queries_,
			{.center = (bounds.min + bounds.max) * 0.5F},
			(bounds.max - bounds.min) * 0.5F,
			kTouchedColor
		);
	}
}

void JoltDebugRendererAdapter::Flush(std::vector<render::Line3D>& out) {
	const std::scoped_lock lock(mutex_);
	if (!pending_queries_.empty()) {
		shown_queries_.swap(pending_queries_);
		pending_queries_.clear();
	}
	out.insert(out.end(), body_lines_.begin(), body_lines_.end());
	out.insert(out.end(), shown_queries_.begin(), shown_queries_.end());
	body_lines_.clear();
}

#endif // ENGINE_PHYSICS_DEBUG_RENDERER

} // namespace engine::physics
