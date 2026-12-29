#include "core_type_scripts.hpp"

#include <algorithm>
#include <cstdint>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "engine/core/core.hpp"
#include "scripting_module.hpp"

namespace engine::scripting {

void RegisterCoreTypesForScripts(const flecs::world& world) {
	RegisterValueTypeForScripts(world, world.component<glm::vec2>("vec2"));
	RegisterValueTypeForScripts(world, world.component<glm::vec3>("vec3"));
	RegisterValueTypeForScripts(world, world.component<glm::vec4>("vec4"));
	RegisterValueTypeForScripts(world, world.component<glm::quat>("quat"));
	RegisterValueTypeForScripts(world, world.component<core::Rgba>());

	RegisterObjectConstructorForScripts(
		world,
		world.component<glm::vec2>("vec2"),
		"float x, float y",
		[](ScriptCallContext& ctx) { new (ctx.GetObject()) glm::vec2(ctx.GetArgFloat(0), ctx.GetArgFloat(1)); }
	);
	RegisterObjectConstructorForScripts(
		world,
		world.component<glm::vec3>("vec3"),
		"float x, float y, float z",
		[](ScriptCallContext& ctx) {
			new (ctx.GetObject()) glm::vec3(ctx.GetArgFloat(0), ctx.GetArgFloat(1), ctx.GetArgFloat(2));
		}
	);
	RegisterObjectConstructorForScripts(
		world,
		world.component<glm::vec4>("vec4"),
		"float x, float y, float z, float w",
		[](ScriptCallContext& ctx) {
			new (ctx.GetObject())
				glm::vec4(ctx.GetArgFloat(0), ctx.GetArgFloat(1), ctx.GetArgFloat(2), ctx.GetArgFloat(3));
		}
	);

	// Channels are clamped to 0..255.
	RegisterObjectConstructorForScripts(
		world,
		world.component<core::Rgba>(),
		"int r, int g, int b, int a",
		[](ScriptCallContext& ctx) {
			const auto channel = [&ctx](const int index) {
				return static_cast<std::uint8_t>(std::clamp(ctx.GetArgInt(index), 0, 255));
			};
			new (ctx.GetObject()) core::Rgba{.r = channel(0), .g = channel(1), .b = channel(2), .a = channel(3)};
		}
	);

	RegisterGlobalConstantsForScripts(
		world,
		{
			{.name = "Vec3_Right",
			 .type = ScriptValueType::MakeObject(world.component<glm::vec3>()),
			 .value_str = "vec3(1.0, 0.0, 0.0)"},
			{.name = "Vec3_Up",
			 .type = ScriptValueType::MakeObject(world.component<glm::vec3>()),
			 .value_str = "vec3(0.0, 1.0, 0.0)"},
			{.name = "Vec3_Forward",
			 .type = ScriptValueType::MakeObject(world.component<glm::vec3>()),
			 .value_str = "vec3(0.0, 0.0, -1.0)"},
		}
	);

	RegisterComponentForScripts(world, world.component<core::Blackboard>());
	RegisterComponentMethodForScripts<&core::Blackboard::GetFloat>(world, "GetFloat");
	RegisterComponentMethodForScripts<&core::Blackboard::SetFloat>(world, "SetFloat");
	RegisterComponentMethodForScripts<&core::Blackboard::GetBool>(world, "GetBool");
	RegisterComponentMethodForScripts<&core::Blackboard::SetBool>(world, "SetBool");
	RegisterComponentMethodForScripts<&core::Blackboard::GetString>(world, "GetString");
	RegisterComponentMethodForScripts<&core::Blackboard::SetString>(world, "SetString");
}

} // namespace engine::scripting
