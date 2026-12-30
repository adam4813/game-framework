#include "part_material.hpp"

namespace engine::render {

namespace {

constexpr unsigned kChannelMax = 255;

// a * b / 255, rounded to nearest.
uint8_t Multiply(const uint8_t a, const uint8_t b) {
	return static_cast<uint8_t>((unsigned{a} * unsigned{b} + kChannelMax / 2) / kChannelMax);
}

flecs::entity_t Either(const flecs::entity_t entity, const flecs::entity_t part) { return entity != 0 ? entity : part; }

} // namespace

RenderMaterial MaterialForPart(const RenderMaterial& entity, const RenderMaterial& part) {
	const assets::Material& e = entity.fields;
	const assets::Material& p = part.fields;
	// What the shader takes comes with it, from whichever material names it.
	const RenderMaterial& shader = entity.surface_shader != 0 ? entity : part;
	return {
		.fields =
			{
				.color =
					{
						.r = Multiply(e.color.r, p.color.r),
						.g = Multiply(e.color.g, p.color.g),
						.b = Multiply(e.color.b, p.color.b),
						.a = Multiply(e.color.a, p.color.a),
					},
				.cast_shadow = e.cast_shadow && p.cast_shadow,
				.unlit = e.unlit || p.unlit,
				.double_sided = e.double_sided || p.double_sided,
				.alpha_cutoff = e.alpha_cutoff > 0.0F ? e.alpha_cutoff : p.alpha_cutoff,
				.metallic = p.metallic,
				.roughness = p.roughness,
				.normal_scale = p.normal_scale,
				.occlusion_strength = p.occlusion_strength,
				.emissive = p.emissive,
				.emissive_strength = p.emissive_strength,
			},
		.albedo = Either(entity.albedo, part.albedo),
		.normal_map = Either(entity.normal_map, part.normal_map),
		.orm_map = Either(entity.orm_map, part.orm_map),
		.emissive_map = Either(entity.emissive_map, part.emissive_map),
		.surface_shader = shader.surface_shader,
		.own_flags = shader.own_flags,
		.textures = shader.textures,
		.first_param = shader.first_param,
		.param_count = shader.param_count,
	};
}

RenderMaterial DrawnMaterial(const RenderFrame& frame, const DrawItem& item) {
	const RenderMaterial& entity = frame.materials[item.material];
	if (item.part_material >= frame.materials.size()) return entity;
	return MaterialForPart(entity, frame.materials[item.part_material]);
}

} // namespace engine::render
