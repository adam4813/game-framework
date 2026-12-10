#include "save_module.hpp"

#include <flecs.h>

#include "engine/ecs/ecs.hpp"
#include "engine/scripting/scripting.hpp"
#include "save_backend.hpp"
#include "save_registry.hpp"
#include "save_slots.hpp"

namespace engine::save {

namespace {

// The save slot functions (save_slots.hpp) as script globals, under the names the Platform save calls had:
// WriteSave, ReadSave, HasSave, DeleteSave, ListSaves.
void RegisterSlotScriptGlobals(const flecs::world& world) {
	using scripting::ScriptCallContext;
	using scripting::ScriptMethodParam;
	using scripting::ScriptMethodSignature;
	using scripting::ScriptValueType;
	const ScriptMethodParam name_param{.type = ScriptValueType::MakeString(), .by_reference = true, .name = "name"};

	// void WriteSave(const string &in name, const string &in data)
	scripting::RegisterGlobalFunctionForScripts(
		world,
		ScriptMethodSignature{
			.name = "WriteSave",
			.return_type = ScriptValueType::MakeVoid(),
			.params = {name_param, {.type = ScriptValueType::MakeString(), .by_reference = true, .name = "data"}},
		},
		[](const ScriptCallContext& ctx, const flecs::world& w) { Write(w, ctx.GetArgString(0), ctx.GetArgString(1)); }
	);

	// string ReadSave(const string &in name): "" for a missing slot
	scripting::RegisterGlobalFunctionForScripts(
		world,
		ScriptMethodSignature{.name = "ReadSave", .return_type = ScriptValueType::MakeString(), .params = {name_param}},
		[](ScriptCallContext& ctx, const flecs::world& w) { ctx.SetReturnString(Read(w, ctx.GetArgString(0))); }
	);

	// bool HasSave(const string &in name)
	scripting::RegisterGlobalFunctionForScripts(
		world,
		ScriptMethodSignature{.name = "HasSave", .return_type = ScriptValueType::MakeBool(), .params = {name_param}},
		[](ScriptCallContext& ctx, const flecs::world& w) { ctx.SetReturnBool(Has(w, ctx.GetArgString(0))); }
	);

	// void DeleteSave(const string &in name)
	scripting::RegisterGlobalFunctionForScripts(
		world,
		ScriptMethodSignature{.name = "DeleteSave", .return_type = ScriptValueType::MakeVoid(), .params = {name_param}},
		[](const ScriptCallContext& ctx, const flecs::world& w) { Delete(w, ctx.GetArgString(0)); }
	);

	// array<string>@ ListSaves(): every slot's name, sorted
	scripting::RegisterGlobalFunctionForScripts(
		world,
		ScriptMethodSignature{.name = "ListSaves", .return_type = ScriptValueType::MakeStringArray(), .params = {}},
		[](ScriptCallContext& ctx, const flecs::world& w) { ctx.SetReturnStringArray(List(w)); }
	);
}

} // namespace

SaveModule::SaveModule(const flecs::world& world) {
	// The registry carries std::function bindings, so it is not reflected for the Explorer; it is a
	// plain owned singleton the game mutates during setup.
	world.component<SaveRegistry>();
	world.set<SaveRegistry>({});

	// No backend set before import (RunApp sets the build's): the world saves nowhere.
	if (!ecs::HasSingleton<SaveBackendSingleton>(world)) {
		SetBackend(world, nullptr); // registers the singleton and installs the null adapter
	}

	RegisterSlotScriptGlobals(world);

	ecs::Log(world).info("[SaveModule] Registered save registry");
}

} // namespace engine::save
