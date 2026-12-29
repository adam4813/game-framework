#include "shadow_debug.hpp"

#include <algorithm>
#include <array>

#include <glm/glm.hpp>

#include "render_frame.hpp"
#include "render_passes.hpp"
#include "shadow_atlas.hpp"

namespace engine::render {

core::Rgba CascadeColor(const uint32_t layer) {
	constexpr std::array<core::Rgba, 4> kColors{{
		{.r = 255, .g = 90, .b = 90, .a = 255},
		{.r = 90, .g = 255, .b = 90, .a = 255},
		{.r = 90, .g = 130, .b = 255, .a = 255},
		{.r = 255, .g = 230, .b = 80, .a = 255},
	}};
	return kColors[layer % kColors.size()];
}

void AppendFrustum(const ShadowView& view, const core::Rgba color, std::vector<Line3D>& lines) {
	const glm::mat4 to_world = glm::inverse(view.view_proj);
	// Bit 0 is x, bit 1 y, bit 2 depth.
	std::array<glm::vec3, 8> corners{};
	for (uint32_t i = 0; i < corners.size(); ++i) {
		const glm::vec4 corner = to_world
								 * glm::vec4(
									 (i & 1U) != 0U ? 1.0F : -1.0F,
									 (i & 2U) != 0U ? 1.0F : -1.0F,
									 (i & 4U) != 0U ? 1.0F : 0.0F,
									 1.0F
								 );
		corners[i] = glm::vec3(corner) / corner.w;
	}
	for (uint32_t i = 0; i < corners.size(); ++i) {
		for (const uint32_t axis : {1U, 2U, 4U}) {
			if ((i & axis) == 0U) lines.push_back({.from = corners[i], .to = corners[i | axis], .color = color});
		}
	}
}

void AppendCubeFaces(const RenderLight& light, std::vector<Line3D>& lines) {
	const float half = std::min(kCubeOutline, light.range);
	const auto corner = [&](const uint32_t i) {
		const glm::vec3 side{
			(i & 1U) != 0U ? half : -half,
			(i & 2U) != 0U ? half : -half,
			(i & 4U) != 0U ? half : -half
		};
		return light.position + side;
	};
	for (uint32_t i = 0; i < 8; ++i) {
		lines.push_back({.from = light.position, .to = corner(i), .color = light.color});
		for (const uint32_t axis : {1U, 2U, 4U}) {
			if ((i & axis) == 0U) lines.push_back({.from = corner(i), .to = corner(i | axis), .color = light.color});
		}
	}
}

void RegisterShadowDebug(const flecs::world& world) {
	world.component<ShadowDebug>()
		.member<bool>("color_cascades")
		.member<bool>("draw_frustums")
		.member<bool>("show_atlas");
	world.set<ShadowDebug>({});

	world.system("ShadowFrustumLines").kind(flecs::OnStore).run([](const flecs::iter& it) {
		auto& frame = it.stage().get_mut<RenderFrame>();
		if (!it.stage().get<ShadowDebug>().draw_frustums || frame.views.empty()) return;
		const auto views = SunShadowViews(frame, frame.views.front(), MainDirectionalLight(frame.lights));
		for (uint32_t layer = 0; layer < views.size(); ++layer) {
			AppendFrustum(views[layer], CascadeColor(layer), frame.lines);
		}
		ShadowAtlas atlas; // where a tile lies doesn't change its view
		flecs::entity_t last = 0;
		for (const LocalShadow& shadow : LocalShadows(frame, frame.views.front(), atlas)) {
			const RenderLight& light = *std::ranges::find(frame.lights, shadow.light, &RenderLight::id);
			if (light.kind == LightKind::Spot) {
				AppendFrustum(shadow.view, light.color, frame.lines);
			}
			else if (light.id != last) {
				AppendCubeFaces(light, frame.lines); // once for its six tiles
			}
			last = light.id;
		}
	});
}

} // namespace engine::render
