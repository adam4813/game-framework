#pragma once

#include <string>

#include <flecs.h>

#include "engine/assets/assets.hpp"
#include "script_context.hpp"
#include "scripting_module.hpp"

namespace engine::scripting {

// Exposes an Asset Role to scripts as two globals, by the asset kind's `name`:
//
//   string Get<name>(Entity e)                        // the path of the Asset e's Role points at; "" for none
//   void Set<name>(Entity e, const string &in path)   // point e's Role at the Asset for path; "" removes it
//
// `use` points an entity's Role at the Asset for a path (assets::Use with the kind's Load function); it is called
// with an empty path to remove the Role. A path is an asset path as the level loader resolves it.
template<typename Role, typename UseFn>
void RegisterAssetRoleForScripts(const flecs::world& world, const std::string& name, UseFn use) {
	const auto entity_type = ScriptValueType::MakeObject(world.component<ScriptEntityRef>());
	const auto string_type = ScriptValueType::MakeString();
	const auto entity_of = [](const ScriptCallContext& ctx) {
		const auto* ref = static_cast<ScriptEntityRef*>(ctx.GetArgObject(0));
		return ref != nullptr ? ref->GetEntity() : flecs::entity{};
	};
	RegisterGlobalFunctionForScripts(
		world,
		ScriptMethodSignature{
			.name = "Get" + name,
			.return_type = string_type,
			.params = {{.type = entity_type, .by_reference = false, .name = "entity"}},
		},
		[entity_of](ScriptCallContext& ctx, const flecs::world&) {
			const flecs::entity e = entity_of(ctx);
			ctx.SetReturnString(e.is_valid() ? assets::PathOf<Role>(e) : std::string{});
		}
	);
	RegisterGlobalFunctionForScripts(
		world,
		ScriptMethodSignature{
			.name = "Set" + name,
			.return_type = ScriptValueType::MakeVoid(),
			.params =
				{{.type = entity_type, .by_reference = false, .name = "entity"},
				 {.type = string_type, .by_reference = true, .name = "path"}},
		},
		[entity_of, use](const ScriptCallContext& ctx, const flecs::world&) {
			const flecs::entity e = entity_of(ctx);
			if (e.is_valid()) {
				use(e, ctx.GetArgString(1));
			}
		}
	);
}

} // namespace engine::scripting
