#include "material.hpp"

#include "engine/ecs/ecs.hpp"
#include "engine/ecs/opaque_containers.hpp"

namespace engine::assets {

void RegisterMaterialComponents(const flecs::world& world) {
	world.component<Material>()
		.member<core::Rgba>("color")
		.member<bool>("cast_shadow")
		.member<bool>("unlit")
		.member<bool>("double_sided")
		.member<float>("alpha_cutoff")
		.member<float>("metallic")
		.member<float>("roughness")
		.member<float>("normal_scale")
		.member<float>("occlusion_strength")
		.member<core::Rgba>("emissive")
		.member<float>("emissive_strength");
	world.component<SurfaceParam>().member<std::string>("name").member<glm::vec4>("value");
	ecs::RegisterVector<SurfaceParam>(world);
	if (!ecs::IsRegistered<std::vector<std::string>>(world)) {
		ecs::RegisterVector<std::string>(world);
	}
	world.component<SurfaceInputs>().member<std::vector<std::string>>("flags").member<std::vector<SurfaceParam>>(
		"params"
	);
	world.component<Translucent>();

	RegisterAssetRole<Albedo>(world);
	RegisterAssetRole<NormalMap>(world);
	RegisterAssetRole<OrmMap>(world);
	RegisterAssetRole<EmissiveMap>(world);
	RegisterAssetRole<UseShader>(world);
}

} // namespace engine::assets
