#include "render_passes.hpp"

#include <algorithm>

#include <glm/gtc/matrix_transform.hpp>

namespace engine::render {

glm::mat4 DrawProjection(const View& view) {
	// Both projections put 1 / half the view's extent (at depth 1, or at every depth) on their diagonal.
	const float half_w = 1.0F / view.proj[0][0];
	const float half_h = 1.0F / view.proj[1][1];
	if (view.projection == Projection::Orthographic) {
		return glm::ortho(-half_w, half_w, -half_h, half_h, kClipNear, kClipFar);
	}
	return glm::frustum(
		-half_w * kClipNear,
		half_w * kClipNear,
		-half_h * kClipNear,
		half_h * kClipNear,
		kClipNear,
		kClipFar
	);
}

glm::mat4 ReversedZProjection(const View& view) {
	const float half_w = 1.0F / view.proj[0][0];
	const float half_h = 1.0F / view.proj[1][1];
	const glm::mat4 zero_to_one = view.projection == Projection::Orthographic
									  ? glm::orthoRH_ZO(-half_w, half_w, -half_h, half_h, kClipNear, kClipFar)
									  : glm::frustumRH_ZO(
											-half_w * kClipNear,
											half_w * kClipNear,
											-half_h * kClipNear,
											half_h * kClipNear,
											kClipNear,
											kClipFar
										);
	// Clip z becomes w - z: depth 0 to 1 turns into 1 to 0.
	glm::mat4 reverse(1.0F);
	reverse[2][2] = -1.0F;
	reverse[3][2] = 1.0F;
	return reverse * zero_to_one;
}

int& BatchedCount(RenderStats& stats, const DrawShape shape) {
	switch (shape) {
	case DrawShape::Cube: return stats.batched_cubes;
	case DrawShape::Sphere: return stats.batched_spheres;
	case DrawShape::Quad: return stats.batched_quads;
	case DrawShape::Capsule: return stats.batched_capsules;
	case DrawShape::Mesh: break;
	}
	return stats.batched_meshes;
}

ViewEye EyeOf(const View& view) {
	const glm::mat4 camera = glm::inverse(view.view);
	return {.position = glm::vec3(camera[3]), .forward = glm::normalize(-glm::vec3(camera[2]))};
}

RenderLight MainDirectionalLight(const std::span<const RenderLight> lights) {
	const auto first = std::ranges::find(lights, LightKind::Directional, &RenderLight::kind);
	if (first != lights.end()) return *first;
	const DirectionalLight defaults{};
	return {
		.kind = LightKind::Directional,
		.direction = defaults.direction,
		.color = defaults.color,
		.intensity = defaults.intensity,
		.casts_shadows = defaults.casts_shadows,
		.specular_strength = defaults.specular_strength,
		.shininess = defaults.shininess,
		.shadow_ground_y = defaults.shadow_ground_y,
		.shadow_color = defaults.shadow_color,
	};
}

void SplitDrawPasses(const RenderFrame& frame, const Frustum& frustum, const glm::vec3 eye, DrawPasses& out) {
	out.direct.clear();
	out.batched.clear();
	out.translucent.clear();
	out.skinned.clear();
	out.runtime.clear();
	out.culled = 0;

	// A runtime mesh Asset carries its MeshData; a model file's Asset carries none, and the Renderer loads it by path.
	out.runtime_meshes.clear();
	for (const FrameAsset& asset : frame.assets) {
		if (asset.kind == assets::AssetType::Mesh && asset.data != nullptr) {
			out.runtime_meshes.push_back(asset.id);
		}
	}
	std::ranges::sort(out.runtime_meshes);

	for (uint32_t i = 0; i < frame.draws.size(); ++i) {
		const DrawItem& item = frame.draws[i];
		// Posed by raylib from an animation set: a skin posed on the CPU only (no set) is drawn unposed there, so it
		// stays with the rigid parts until the swap.
		const bool skinned =
			item.extra != kNoExtra && item.extra < frame.skins.size() && frame.skins[item.extra].animation_set != 0;
		if (!skinned && !frustum.ContainsSphere(item.bounds.center, item.bounds.radius * kCullMargin)) {
			++out.culled;
			continue;
		}
		if ((item.flags & draw_flags::kTranslucent) != 0U) {
			out.translucent.push_back(i);
		}
		else if (item.shape != DrawShape::Mesh) {
			out.batched.push_back(i);
		}
		else if (skinned) {
			out.skinned.push_back(i);
		}
		else if (std::ranges::binary_search(out.runtime_meshes, item.mesh)) {
			out.runtime.push_back(i);
		}
		else if ((item.flags & draw_flags::kWireframe) != 0U) {
			out.direct.push_back(i); // the batch can't instance a wireframe
		}
		else {
			out.batched.push_back(i);
		}
	}
	out.direct.insert(out.direct.end(), out.skinned.begin(), out.skinned.end());
	out.direct.insert(out.direct.end(), out.runtime.begin(), out.runtime.end());

	SortTranslucent(frame.draws, eye, out.translucent);
}

void SortTranslucent(const std::span<const DrawItem> draws, const glm::vec3 eye, std::vector<uint32_t>& items) {
	const auto distance_squared = [draws, eye](const uint32_t i) {
		const glm::vec3 offset = draws[i].bounds.center - eye;
		return glm::dot(offset, offset);
	};
	// A total order, so the Frame order (which a table move changes) never decides it.
	std::ranges::sort(items, [&](const uint32_t a, const uint32_t b) {
		const float da = distance_squared(a);
		const float db = distance_squared(b);
		if (da != db) return da > db;
		if (draws[a].entity != draws[b].entity) return draws[a].entity < draws[b].entity;
		if (draws[a].part != draws[b].part) return draws[a].part < draws[b].part;
		return a < b;
	});
}

} // namespace engine::render
