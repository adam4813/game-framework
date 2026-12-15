// A model file's Assets (ADR 0012): the mesh Asset, its material Assets and their images, and the animation set, built
// from the glTF importer's CPU data.
//
// A material Asset is what a level's material entity is (render::Material and the texture Asset Roles), so this file
// reaches into the render module's components, as the scripting bindings reach into this module. LoadMesh makes
// material Assets only in a world that registered them.

#include <string>
#include <utility>

#include "assets_module.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/render/render_components.hpp"
#include "gltf_importer.hpp"
#include "image_file.hpp"

namespace engine::assets {

namespace {

// The extension DecodeImageBytes needs for an embedded image's MIME type; PNG when the file doesn't say.
std::string_view ExtensionOf(const std::string_view mime_type) { return mime_type == "image/jpeg" ? ".jpg" : ".png"; }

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
	const std::string path = std::string{file} + "#image/" + std::to_string(index);
	return LoadPathAsset(world, AssetType::Texture, path, [&](const flecs::entity texture) {
		ImageData data;
		if (auto decoded = DecodeImageBytes(image.bytes, ExtensionOf(image.mime_type))) {
			data = {
				.width = decoded->width,
				.height = decoded->height,
				.version = 0,
				.rgba = std::move(decoded->rgba),
				.sampler = {.filter = TextureFilter::Mipmapped, .wrap = TextureWrap::Repeat},
			};
		}
		else {
			ecs::Log(world).warn("[AssetModule] Can't decode image '{}'", path);
		}
		texture.set<ImageData>(std::move(data));
	});
}

// The material Asset at "<file>#material/<name>": render::Material from the glTF factors, Translucent for BLEND, and a
// texture Asset Role pair per map. Metallic, roughness and emissive factors wait for phase 3's PBR fields.
flecs::entity MaterialAsset(
	const flecs::world& world,
	const std::string_view file,
	const ImportedModel& model,
	const ImportedMaterial& material
) {
	const std::string path = std::string{file} + "#material/" + material.name;
	return LoadPathAsset(world, AssetType::Material, path, [&](const flecs::entity asset) {
		const glm::vec4 c = glm::clamp(material.base_color, 0.0F, 1.0F) * 255.0F;
		asset.set<render::Material>({
			.color =
				{
					.r = static_cast<uint8_t>(c.r + 0.5F),
					.g = static_cast<uint8_t>(c.g + 0.5F),
					.b = static_cast<uint8_t>(c.b + 0.5F),
					.a = static_cast<uint8_t>(c.a + 0.5F),
				},
			.double_sided = material.double_sided,
			.alpha_cutoff = material.alpha_mode == AlphaMode::Mask ? material.alpha_cutoff : 0.0F,
		});
		if (material.alpha_mode == AlphaMode::Blend) {
			asset.add<render::Translucent>();
		}
		Use<render::Albedo>(asset, ImageAsset(world, file, model, material.base_color_image));
		Use<render::NormalMap>(asset, ImageAsset(world, file, model, material.normal_image));
		Use<render::EmissiveMap>(asset, ImageAsset(world, file, model, material.emissive_image));
		// The engine packs occlusion, roughness and metalness in one map, as glTF exporters usually do.
		const int orm =
			material.metallic_roughness_image >= 0 ? material.metallic_roughness_image : material.occlusion_image;
		if (material.occlusion_image >= 0 && material.occlusion_image != orm) {
			ecs::Log(world).warn(
				"[AssetModule] '{}': an occlusion map apart from the metallic-roughness map is ignored",
				path
			);
		}
		Use<render::OrmMap>(asset, ImageAsset(world, file, model, orm));
	});
}

void LogWarnings(const flecs::world& world, const std::string_view path, const std::vector<std::string>& warnings) {
	for (const std::string& warning : warnings) {
		ecs::Log(world).warn("[AssetModule] '{}': {}", path, warning);
	}
}

} // namespace

flecs::entity LoadMesh(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Mesh, path, [&](const flecs::entity mesh) {
		auto imported = ImportGltfModel(std::string{path});
		if (!imported) {
			ecs::Log(world).warn("[AssetModule] No mesh: {}", imported.error());
			mesh.set<MeshBounds>({}).set<MeshParts>({});
			return;
		}
		ImportedModel& model = *imported;
		LogWarnings(world, path, model.warnings);
		if (model.mesh.indices.empty()) {
			ecs::Log(world).warn("[AssetModule] No triangles read from model '{}'", path);
		}

		if (ecs::IsRegistered<render::Material>(world)) {
			std::vector<flecs::entity> materials(model.materials.size());
			for (size_t i = 0; i < model.parts.parts.size(); ++i) {
				const int index = model.part_materials[i];
				if (index < 0) continue;
				flecs::entity& material = materials[static_cast<size_t>(index)];
				if (!material) {
					material = MaterialAsset(world, path, model, model.materials[static_cast<size_t>(index)]);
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
	return LoadPathAsset(world, AssetType::Animation, path, [&](const flecs::entity set) {
		auto imported = ImportGltfClips(std::string{path});
		if (!imported) {
			ecs::Log(world).warn("[AssetModule] No animation clips: {}", imported.error());
			set.set<AnimationClips>({});
			return;
		}
		LogWarnings(world, path, imported->warnings);
		if (imported->clips.empty()) {
			ecs::Log(world).warn("[AssetModule] No animation clips read from '{}'", path);
		}
		set.set<AnimationClips>({std::move(imported->clips)});
	});
}

} // namespace engine::assets
