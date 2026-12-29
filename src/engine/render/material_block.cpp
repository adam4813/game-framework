#include "material_block.hpp"

#include <cstring>

#include <glm/glm.hpp>

#include "engine/core/srgb.hpp"

namespace engine::render {

MaterialBlock PackMaterialBlock(
	const RenderMaterial& material,
	const gfx::ManifestEntry* entry,
	const std::span<const glm::vec4> params
) {
	MaterialBlock block{};
	const core::Rgba& c = material.fields.color;
	const glm::vec4 color{core::ToLinear(c), static_cast<float>(c.a) / core::kRgbaChannelMax};
	std::memcpy(block.data(), &color, sizeof(color));
	std::memcpy(block.data() + sizeof(color), &material.fields.alpha_cutoff, sizeof(float));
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
