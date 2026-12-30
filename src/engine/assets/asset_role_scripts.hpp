#pragma once

#include <string>
#include <type_traits>

#include <flecs.h>

#include "assets_module.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::assets {

namespace detail {

// The entity that holds an Asset Role for the method's receiver: what `HolderOf` finds, else the receiver itself.
template<auto HolderOf>
[[nodiscard]] flecs::entity RoleHolder(const scripting::IScriptCallContext& ctx) {
	const flecs::entity receiver = scripting::ScriptReceiver(ctx);
	if constexpr (!std::is_null_pointer_v<decltype(HolderOf)>) {
		const flecs::entity holder = receiver.is_valid() ? HolderOf(receiver) : flecs::entity{};
		return holder.is_valid() ? holder : receiver;
	}
	else {
		return receiver;
	}
}

} // namespace detail

// Exposes an Asset Role to scripts as methods on Entity, named after the role:
//
//   string Get<name>() const            // the path of the Asset the Role points at; "" for none or a runtime Asset
//   void Set<name>(const string &in path) // point the Role at the Asset for path (Role::kLoad); "" removes it
//   void Set<name>(Entity asset)          // point the Role at a runtime Asset; a null Entity removes it
//
// A path is an asset path as the level loader resolves it. `name` must not be a script component's, whose Get<T> and
// Set<T> it would clash with.
//
// `HolderOf` is the traversal, as ScriptTraversal is for a component: a function from the entity the script names to
// the one that holds the Role, with an invalid result meaning the entity itself. A material's roles pass
// render::MaterialSourceOf, the lookup the renderer draws with. It's a function rather than a relationship to follow
// because the relationship alone can't say when to stop: an entity with its own Material draws with it, whatever its
// RenderWith names and whether or not it has the Role yet.
template<typename Role, auto HolderOf = nullptr>
void RegisterAssetRoleForScripts(const flecs::world& world, const std::string& name) {
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "Get" + name, .return_type = scripting::ScriptValueType::MakeString(), .params = {}, .is_const = true},
		[](scripting::IScriptCallContext& ctx) {
			const flecs::entity holder = detail::RoleHolder<HolderOf>(ctx);
			ctx.SetReturnString(holder.is_valid() ? PathOf<Role>(holder) : std::string{});
		}
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "Set" + name,
		 .return_type = scripting::ScriptValueType::MakeVoid(),
		 .params = {{.type = scripting::ScriptValueType::MakeString(), .by_reference = true, .name = "path"}}},
		[](scripting::IScriptCallContext& ctx) {
			const flecs::entity holder = detail::RoleHolder<HolderOf>(ctx);
			if (holder.is_valid()) {
				UsePath<Role>(holder, ctx.GetArgString(0));
			}
		}
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "Set" + name,
		 .return_type = scripting::ScriptValueType::MakeVoid(),
		 .params =
			 {{.type = scripting::ScriptValueType::MakeObject(world.component<scripting::ScriptEntityRef>()),
			   .by_reference = false,
			   .name = "asset"}}},
		[](scripting::IScriptCallContext& ctx) {
			const flecs::entity holder = detail::RoleHolder<HolderOf>(ctx);
			if (!holder.is_valid()) {
				return;
			}
			const flecs::entity asset = scripting::ScriptEntityArg(ctx, 0);
			// On a stage, an Asset made in the same batch doesn't have its AssetKind yet.
			if (asset.is_valid() && !asset.has<AssetKind>() && !asset.world().is_stage()) {
				ecs::Log(asset.world())
					.warn(
						"[Script] '{}' is not an Asset, so '{}' can't use it",
						asset.name().c_str(),
						holder.name().c_str()
					);
				return;
			}
			Use<Role>(holder, asset);
		}
	);
}

} // namespace engine::assets
