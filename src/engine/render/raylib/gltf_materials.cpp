#include "gltf_materials.hpp"

#include "engine/assets/cgltf_prefixed.hpp"

namespace engine::render {

std::vector<bool> LoadGltfDoubleSidedMaterials(const std::string& path) {
	const assets::GltfData data = assets::ParseGltf(path);
	if (data == nullptr) return {};

	std::vector<bool> flags(data->materials_count);
	for (cgltf_size i = 0; i < data->materials_count; ++i) {
		flags[i] = data->materials[i].double_sided != 0;
	}
	return flags;
}

} // namespace engine::render
