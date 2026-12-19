#include "material_block.hpp"

#include <cstring>

#include <glm/glm.hpp>

namespace engine::render {

namespace {

constexpr float kChannelMax = 255.0F;

// Bytes a param of `type` fills in the block: its components, 4 bytes each.
std::size_t BytesOf(const gfx::ParamType type) {
	switch (type) {
	case gfx::ParamType::F32: return 4;
	case gfx::ParamType::Vec2: return 8;
	case gfx::ParamType::Vec3: return 12;
	case gfx::ParamType::Vec4:
	case gfx::ParamType::Color: return 16;
	}
	return 4;
}

} // namespace

MaterialBlock PackMaterialBlock(
	const RenderMaterial& material,
	const gfx::ManifestEntry* entry,
	const std::span<const glm::vec4> params
) {
	MaterialBlock block{};
	const core::Rgba& c = material.fields.color;
	const glm::vec4 color = glm::vec4(c.r, c.g, c.b, c.a) / kChannelMax;
	std::memcpy(block.data(), &color, sizeof(color));
	std::memcpy(block.data() + sizeof(color), &material.fields.alpha_cutoff, sizeof(float));
	if (entry == nullptr) return block;

	for (std::size_t i = 0; i < entry->params.size(); ++i) {
		const gfx::ManifestParam& param = entry->params[i];
		const std::size_t at = std::size_t{material.first_param} + i;
		const glm::vec4 value = i < material.param_count && at < params.size() ? params[at] : param.value;
		std::memcpy(block.data() + param.offset, &value, BytesOf(param.type));
	}
	return block;
}

} // namespace engine::render
