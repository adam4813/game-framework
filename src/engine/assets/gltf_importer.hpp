#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "assets_components.hpp"

// The engine's one glTF importer (ADR 0012): a .glb/.gltf file read on the CPU with cgltf, with no window or GPU, into
// the data its Assets hold. LoadMesh and LoadAnimationSet (model_assets.cpp) turn the results into entities.
//
// Supported: triangles (strips and fans converted, their parts after the triangle lists'; a primitive with no indices
// given them), skins of any size (the first skin), base color, metallic-roughness, normal, occlusion and emissive maps,
// KHR_materials_emissive_strength, alphaMode, doubleSided, COLOR_0, TEXCOORD_0, TANGENT, sparse accessors and KHR_mesh_quantization, and PNG/JPEG images,
// embedded or external. An animated file with no skin gets a generated rigid one (ImportGltfModel). Warned and ignored: morph targets, TEXCOORD_1, KHR_texture_transform and other material
// extensions, points and lines, skins past the first. Failing the load: Draco, meshopt, KTX2/basisu, and any other
// extension the file requires.
namespace engine::assets {

// An image a material uses: embedded in the file (a buffer view or a data: URI) or a file of its own.
struct ImportedImage {
	std::string path;           // an external image's file, resolved against the model's folder; empty when embedded
	std::vector<uint8_t> bytes; // an embedded image's encoded file (PNG, JPEG)
};

// How a material's alpha is used, after glTF's alphaMode.
enum class AlphaMode {
	Opaque,
	Mask,  // texels with alpha below `alpha_cutoff` are not drawn
	Blend, // alpha blends
};

// One glTF material. Image fields index ImportedModel::images, -1 for none.
struct ImportedMaterial {
	std::string name; // the material's name, or its index when it has none (unique within the file)
	glm::vec4 base_color{1.0F};
	float metallic{1.0F};
	float roughness{1.0F};
	float normal_scale{1.0F};
	float occlusion_strength{1.0F};
	glm::vec3 emissive{0.0F};
	float emissive_strength{1.0F};
	AlphaMode alpha_mode{AlphaMode::Opaque};
	float alpha_cutoff{0.5F};
	bool double_sided{false};
	int base_color_image{-1};
	int metallic_roughness_image{-1};
	int normal_image{-1};
	int occlusion_image{-1};
	int emissive_image{-1};
};

// A model file's mesh, materials and images. `part_materials[i]` is part i's index in `materials`, -1 for none.
struct ImportedModel {
	MeshAsset mesh;
	MeshParts parts; // part materials left 0: entities are LoadMesh's to make
	std::vector<int> part_materials;
	std::vector<ImportedMaterial> materials;
	std::vector<ImportedImage> images;
	std::vector<std::string> warnings; // what was ignored, one line each, for the caller to log
};

// A model file's clips and what was ignored.
struct ImportedClips {
	std::vector<AnimationClip> clips;
	std::vector<std::string> warnings;
};

// Reads the mesh, materials and images of the model file at `path`. The error says why the file can't be used: missing,
// unparsable, or needing an unsupported extension. A file with no skin whose animations move nodes gets a rigid skin,
// so it is posed like a skinned one: an unnamed identity root joint, then a joint for each animated node and each
// ancestor of one (in file order, named after its node), every vertex weighing 1.0 on its node's nearest jointed
// ancestor, or on the root.
[[nodiscard]] std::expected<ImportedModel, std::string> ImportGltfModel(const std::string& path);

// Reads the clips of the model file at `path`, in file order. Fails as ImportGltfModel does.
[[nodiscard]] std::expected<ImportedClips, std::string> ImportGltfClips(const std::string& path);

} // namespace engine::assets
