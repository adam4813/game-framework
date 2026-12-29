// A model file's Assets (ADR 0012): the mesh Asset, its material Assets and their images, and the animation set, built
// from the glTF importer's CPU data.
//
// A material Asset is what a level's material entity is (render::Material and the texture Asset Roles), so this file
// reaches into the render module's components, as the scripting bindings reach into this module. LoadMesh makes
// material Assets only in a world that registered them.

#include <optional>
#include <string>
#include <utility>

#include "assets_module.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/render/render.hpp"
#include "gltf_importer.hpp"
#include "image_file.hpp"

namespace engine::assets {

namespace {

std::string ImagePath(const std::string_view file, const int index) {
	return std::string{file} + "#image/" + std::to_string(index);
}

// The texture Asset of the model's image `index`: an external image at its own path, shared with every other user of
// that file; an embedded one at "<file>#image/<index>". Invalid for -1.
flecs::entity
ImageAsset(const flecs::world& world, const std::string_view file, const ImportedModel& model, const int index) {
	if (index < 0 || static_cast<size_t>(index) >= model.images.size()) {
		return {};
	}
	const ImportedImage& image = model.images[static_cast<size_t>(index)];
	if (!image.path.empty()) {
		return LoadTexture(world, image.path);
	}
	const std::string path = ImagePath(file, index);
	return LoadPathAsset(world, AssetType::Texture, path, [&](const flecs::entity texture, const std::string&) {
		std::optional<DecodedImage> decoded = DecodeImageBytes(image.bytes);
		if (!decoded) {
			ecs::Log(world).warn("[AssetModule] Can't decode image '{}'", path);
		}
		texture.set<ImageData>(FileImageData(std::move(decoded)));
	});
}

// The ORM map of `material`: its metallic-roughness image. glTF gives that image's red channel no meaning unless the
// occlusion map is the same image, so otherwise this is a copy whose red is white (no occlusion), at
// "<file>#image/<index>/metallic_roughness".
flecs::entity OrmAsset(
	const flecs::world& world,
	const std::string_view file,
	const ImportedModel& model,
	const ImportedMaterial& material
) {
	const int index = material.metallic_roughness_image;
	if (index < 0 || static_cast<size_t>(index) >= model.images.size() || index == material.occlusion_image) {
		return ImageAsset(world, file, model, index);
	}
	const std::string path = ImagePath(file, index) + "/metallic_roughness";
	return LoadPathAsset(world, AssetType::Texture, path, [&](const flecs::entity texture, const std::string&) {
		const ImportedImage& image = model.images[static_cast<size_t>(index)];
		std::optional<DecodedImage> decoded =
			image.path.empty() ? DecodeImageBytes(image.bytes) : DecodeImageFile(image.path);
		if (!decoded) {
			ecs::Log(world).warn("[AssetModule] Can't decode image '{}'", path);
		}
		ImageData data = FileImageData(std::move(decoded));
		for (size_t red = 0; red < data.rgba.size(); red += 4) {
			data.rgba[red] = 255;
		}
		texture.set<ImageData>(std::move(data));
	});
}

// A glTF color factor, which is linear, as a Material's color, which is sRGB-encoded.
core::Rgba FactorColor(const glm::vec4& factor) {
	const glm::vec4 c = glm::clamp(factor, 0.0F, 1.0F);
	const auto channel = [](const float value) { return static_cast<uint8_t>(value * core::kRgbaChannelMax + 0.5F); };
	return {
		.r = channel(core::LinearToSrgb(c.r)),
		.g = channel(core::LinearToSrgb(c.g)),
		.b = channel(core::LinearToSrgb(c.b)),
		.a = channel(c.a),
	};
}

// The material Asset at "<file>#material/<name>": render::Material from the glTF factors, Translucent for BLEND, and a
// texture Asset Role pair per map.
flecs::entity MaterialAsset(
	const flecs::world& world,
	const std::string_view file,
	const ImportedModel& model,
	const ImportedMaterial& material
) {
	const std::string path = std::string{file} + "#material/" + material.name;
	return LoadPathAsset(world, AssetType::Material, path, [&](const flecs::entity asset, const std::string&) {
		asset.set<render::Material>({
			.color = FactorColor(material.base_color),
			.double_sided = material.double_sided,
			.alpha_cutoff = material.alpha_mode == AlphaMode::Mask ? material.alpha_cutoff : 0.0F,
			.metallic = material.metallic,
			.roughness = material.roughness,
			.normal_scale = material.normal_scale,
			.occlusion_strength = material.occlusion_strength,
			.emissive = FactorColor({material.emissive, 1.0F}),
			.emissive_strength = material.emissive_strength,
		});
		if (material.alpha_mode == AlphaMode::Blend) {
			asset.add<render::Translucent>();
		}
		Use<render::Albedo>(asset, ImageAsset(world, file, model, material.base_color_image));
		Use<render::NormalMap>(asset, ImageAsset(world, file, model, material.normal_image));
		Use<render::EmissiveMap>(asset, ImageAsset(world, file, model, material.emissive_image));
		// The engine packs occlusion, roughness and metalness in one map, as glTF exporters usually do, so an occlusion map
		// of its own has no role.
		if (material.occlusion_image >= 0 && material.occlusion_image != material.metallic_roughness_image) {
			ecs::Log(world).warn(
				"[AssetModule] '{}': an occlusion map apart from the metallic-roughness map is ignored",
				path
			);
		}
		Use<render::OrmMap>(asset, OrmAsset(world, file, model, material));
	});
}

void LogWarnings(const flecs::world& world, const std::string_view path, const std::vector<std::string>& warnings) {
	for (const std::string& warning : warnings) {
		ecs::Log(world).warn("[AssetModule] '{}': {}", path, warning);
	}
}

} // namespace

flecs::entity LoadMesh(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Mesh, path, [&](const flecs::entity mesh, const std::string& file) {
		auto imported = ImportGltfModel(file);
		if (!imported) {
			ecs::Log(world).warn("[AssetModule] No mesh: {}", imported.error());
			mesh.set<MeshBounds>({}).set<MeshParts>({});
			return;
		}
		ImportedModel& model = *imported;
		LogWarnings(world, file, model.warnings);
		if (model.mesh.indices.empty()) {
			ecs::Log(world).warn("[AssetModule] No triangles read from model '{}'", file);
		}

		if (ecs::IsRegistered<render::Material>(world)) {
			std::vector<flecs::entity> materials(model.materials.size());
			for (size_t i = 0; i < model.parts.parts.size(); ++i) {
				const int index = model.part_materials[i];
				if (index < 0) continue;
				flecs::entity& material = materials[static_cast<size_t>(index)];
				if (!material) {
					material = MaterialAsset(world, file, model, model.materials[static_cast<size_t>(index)]);
					mesh.add<PartMaterial>(material);
				}
				model.parts.parts[i].material = material.id();
			}
		}
		mesh.set<MeshBounds>(MeshBounds::Around(model.mesh.positions))
			.set<MeshParts>(std::move(model.parts))
			.set<MeshAsset>(std::move(model.mesh));
	});
}

flecs::entity LoadAnimationSet(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Animation, path, [&](const flecs::entity set, const std::string& file) {
		auto imported = ImportGltfClips(file);
		if (!imported) {
			ecs::Log(world).warn("[AssetModule] No animation clips: {}", imported.error());
			set.set<AnimationClips>({});
			return;
		}
		LogWarnings(world, file, imported->warnings);
		if (imported->clips.empty()) {
			ecs::Log(world).warn("[AssetModule] No animation clips read from '{}'", file);
		}
		set.set<AnimationClips>({std::move(imported->clips)});
	});
}

} // namespace engine::assets
