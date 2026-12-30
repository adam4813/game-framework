#include "material_block.hpp"

#include <cstring>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"

namespace engine::render {

namespace {

// The block's fixed start, laid out as MaterialDeclarations' WGSL struct.
struct EngineFields {
	glm::vec4 color;
	glm::vec3 emissive;
	float alpha_cutoff;
	float metallic;
	float roughness;
	float normal_scale;
	float occlusion_strength;
};
static_assert(sizeof(EngineFields) == gfx::kMaterialEngineBytes);

} // namespace

MaterialBlock PackMaterialBlock(
	const RenderMaterial& material,
	const gfx::ManifestEntry* entry,
	const std::span<const glm::vec4> params
) {
	MaterialBlock block{};
	const assets::Material& m = material.fields;
	const EngineFields fields{
		.color = {core::ToLinear(m.color), static_cast<float>(m.color.a) / core::kRgbaChannelMax},
		.emissive = core::ToLinear(m.emissive) * m.emissive_strength,
		.alpha_cutoff = m.alpha_cutoff,
		.metallic = m.metallic,
		.roughness = m.roughness,
		.normal_scale = m.normal_scale,
		.occlusion_strength = m.occlusion_strength,
	};
	std::memcpy(block.data(), &fields, sizeof(fields));
	if (entry == nullptr) return block;

	for (std::size_t i = 0; i < entry->params.size(); ++i) {
		const gfx::ManifestParam& param = entry->params[i];
		const std::size_t at = std::size_t{material.first_param} + i;
		glm::vec4 value = i < material.param_count && at < params.size() ? params[at] : param.value;
		if (param.type == gfx::ParamType::Color) {
			value.r = core::SrgbToLinear(value.r);
			value.g = core::SrgbToLinear(value.g);
			value.b = core::SrgbToLinear(value.b);
		}
		std::memcpy(block.data() + param.offset, &value, gfx::ParamSize(param.type));
	}
	return block;
}

} // namespace engine::render
