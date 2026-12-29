#include "pipeline_warm_up.hpp"

#include <algorithm>

#include "part_material.hpp"
#include "render_passes.hpp"
#include "shadow_views.hpp"
#include "shape_mesh.hpp"

namespace engine::render {

namespace {

// SplitMix64's finalizer: spreads one Asset's (id, version) over 64 bits, so a sum of them rarely collides.
uint64_t Mix(uint64_t value) {
	value += 0x9E3779B97F4A7C15ULL;
	value = (value ^ (value >> 30U)) * 0xBF58476D1CE4E5B9ULL;
	value = (value ^ (value >> 27U)) * 0x94D049BB133111EBULL;
	return value ^ (value >> 31U);
}

} // namespace

gfx::SurfacePipelineKey SurfaceKeyOf(
	const RenderMaterial& surface,
	const DrawItem& item,
	const glm::mat4& model,
	const uint32_t samples,
	const bool prepassed
) {
	const Material& material = surface.fields;
	const bool translucent = (item.flags & draw_flags::kTranslucent) != 0U;
	return {
		.shader = surface.surface_shader,
		.variant =
			{
				.pass = translucent ? gfx::PassKind::Translucent : gfx::PassKind::Opaque,
				.alpha_mask = material.alpha_cutoff > 0.0F,
				.unlit = material.unlit || (item.flags & draw_flags::kUnlit) != 0U,
				.own_flags = surface.own_flags,
			},
		.raster =
			{
				.double_sided = material.double_sided || (item.flags & draw_flags::kDoubleSided) != 0U,
				.mirrored = glm::determinant(glm::mat3(model)) < 0.0F,
			},
		.samples = samples,
		.prepassed = prepassed && !translucent,
	};
}

gfx::SurfacePipelineKey PrepassKeyOf(const gfx::SurfacePipelineKey& opaque) {
	gfx::SurfacePipelineKey key = opaque;
	key.variant.pass = gfx::PassKind::DepthOnly;
	key.prepassed = false;
	return key;
}

gfx::SurfacePipelineKey DepthOnlyKeyOf(
	const RenderMaterial& material,
	const DrawItem& item,
	const glm::mat4& model,
	const uint32_t samples,
	const gfx::DepthBias bias
) {
	gfx::SurfacePipelineKey key = SurfaceKeyOf(material, item, model, samples, false);
	key.variant.pass = gfx::PassKind::DepthOnly;
	key.variant.unlit = false;
	key.bias = bias;
	return key;
}

std::vector<gfx::SurfacePipelineKey> DeriveWarmUp(const RenderFrame& frame, const uint32_t samples) {
	const bool shadows = MainDirectionalLight(frame.lights).casts_shadows;
	std::vector<gfx::SurfacePipelineKey> keys;
	for (const DrawItem& item : frame.draws) {
		if (item.material >= frame.materials.size()) continue;
		const RenderMaterial material = DrawnMaterial(frame, item);
		const bool casts = shadows && CastsShadow(frame, item);
		const auto add = [&](UnitShape, const glm::mat4& model) {
			keys.push_back(SurfaceKeyOf(material, item, model, samples, frame.settings.depth_prepass));
			if (keys.back().prepassed) keys.push_back(PrepassKeyOf(keys.back()));
			if (casts) keys.push_back(DepthOnlyKeyOf(material, item, model, 1, kShadowBias));
		};
		if (!ForEachUnitPart(item, add)) {
			add(UnitShape::Cube, item.transform); // a mesh part: placed by its transform alone
		}
	}
	std::ranges::sort(keys);
	const auto [first, last] = std::ranges::unique(keys);
	keys.erase(first, last);
	return keys;
}

uint64_t AssetListVersion(const std::span<const FrameAsset> assets) {
	uint64_t version = Mix(assets.size());
	for (const FrameAsset& asset : assets) {
		version += Mix(Mix(asset.id) ^ asset.version);
	}
	return version;
}

} // namespace engine::render
