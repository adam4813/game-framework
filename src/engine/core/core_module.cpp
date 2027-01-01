#include "core_module.hpp"

#include <cstdint>
#include <string>

#include <flecs.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "asset_root.hpp"
#include "blackboard.hpp"
#include "core_types.hpp"
#include "engine/ecs/ecs.hpp"
#include "stop_steps.hpp"

namespace engine::core {

CoreModule::CoreModule(const flecs::world& world) {
	// Register std::string as an opaque type with Flecs so that it can be used in components and serialized.
	world.component<std::string>("string")
		.opaque(flecs::String)
		.assign_string([](std::string* data, const char* value) { *data = value; })
		.serialize([](const flecs::serializer* s, const std::string* data) {
			const char* str = data->c_str();
			return s->value(flecs::String, &str);
		});

	world.component<glm::vec2>("vec2").member<float>("x").member<float>("y");
	world.component<glm::vec3>("vec3").member<float>("x").member<float>("y").member<float>("z");
	world.component<glm::vec4>("vec4").member<float>("x").member<float>("y").member<float>("z").member<float>("w");
	// glm::quat stores x, y, z, w in memory (w last), the order reflected here.
	world.component<glm::quat>("quat").member<float>("x").member<float>("y").member<float>("z").member<float>("w");
	world.component<Rgba>()
		.member<std::uint8_t>("r")
		.member<std::uint8_t>("g")
		.member<std::uint8_t>("b")
		.member<std::uint8_t>("a");

	world.component<Blackboard>(); // its maps have no Flecs reflection
	world.component<AssetRoot>().member<std::string>("path");
	world.set<AssetRoot>({}); // the working directory, until the WindowModule sets it
	world.component<StopSteps>();
	world.set<StopSteps>({});

	ecs::Log(world).info("[CoreModule] Registered core types");
}

} // namespace engine::core
