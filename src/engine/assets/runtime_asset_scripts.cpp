#include "runtime_asset_scripts.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

#include "assets_module.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::assets {

namespace {

using scripting::IScriptCallContext;
using scripting::ReadScriptArray;
using scripting::ScriptEntityRef;
using scripting::ScriptReceiver;
using scripting::ScriptValueType;

void ReturnEntity(IScriptCallContext& ctx, const flecs::entity entity) {
	new (ctx.GetReturnObjectLocation()) ScriptEntityRef(entity);
}

// An array<Rgba> argument as an image's bytes.
std::vector<uint8_t> ReadPixels(const IScriptCallContext& ctx, const int index) {
	const std::vector<const void*> pixels = ctx.GetArgArray(index);
	std::vector<uint8_t> rgba;
	rgba.reserve(pixels.size() * 4);
	for (const void* pixel : pixels) {
		const auto& c = *static_cast<const core::Rgba*>(pixel);
		rgba.insert(rgba.end(), {c.r, c.g, c.b, c.a});
	}
	return rgba;
}

// The receiver's runtime data of type T, or null, with a warning naming `method`, when it has none: it isn't a runtime
// Asset of that kind, or it was made in this same deferred batch. A path Asset's data is its file's, shared by every
// user, so a script can't write it.
template<typename T>
const T* WritableData(const flecs::entity asset, const char* method) {
	if (!asset.is_valid()) {
		return nullptr;
	}
	const T* data = asset.has<AssetPath>() ? nullptr : asset.try_get<T>();
	if (data == nullptr) {
		ecs::Log(asset.world())
			.warn(
				"[Script] {}: not a runtime Asset of that kind (one made in PostTick or a callback takes data from the "
				"next frame)",
				method
			);
	}
	return data;
}

// Whether `count` per-vertex values fit `mesh`, with a warning naming `method` when they don't.
bool FitsMesh(const flecs::entity mesh, const MeshData& data, const size_t count, const char* method) {
	if (count == data.positions.size()) {
		return true;
	}
	ecs::Log(mesh.world()).warn("[Script] {}: {} values for {} vertices", method, count, data.positions.size());
	return false;
}

void CreateImageMethod(IScriptCallContext& ctx) {
	const flecs::entity owner = ScriptReceiver(ctx);
	const int width = ctx.GetArgInt(0);
	const int height = ctx.GetArgInt(1);
	std::vector<uint8_t> rgba = ReadPixels(ctx, 2);
	if (!owner.is_valid()) {
		ReturnEntity(ctx, {});
		return;
	}
	if (width <= 0 || height <= 0 || rgba.size() != static_cast<size_t>(width) * static_cast<size_t>(height) * 4) {
		ecs::Log(owner.world())
			.warn("[Script] CreateImage: {} pixels for a {}x{} image", rgba.size() / 4, width, height);
		ReturnEntity(ctx, {});
		return;
	}
	ReturnEntity(ctx, CreateImage(owner.world(), width, height, std::move(rgba)).add<OwnedBy>(owner));
}

void CreateMeshMethod(IScriptCallContext& ctx) {
	const flecs::entity owner = ScriptReceiver(ctx);
	std::vector<glm::vec3> positions = ReadScriptArray<glm::vec3>(ctx, 0);
	const std::vector<int> indices = ReadScriptArray<int>(ctx, 1);
	if (!owner.is_valid()) {
		ReturnEntity(ctx, {});
		return;
	}
	const auto count = static_cast<int64_t>(positions.size());
	const bool in_range = std::ranges::all_of(indices, [count](const int i) { return i >= 0 && i < count; });
	if (positions.empty()
		|| positions.size() > kMaxMeshVertices
		|| indices.empty()
		|| indices.size() % 3 != 0
		|| !in_range) {
		ecs::Log(owner.world())
			.warn(
				"[Script] CreateMesh: {} vertices and {} indices don't make triangles: it takes 1 to {} vertices, and "
				"three indices into them per triangle",
				positions.size(),
				indices.size(),
				kMaxMeshVertices
			);
		ReturnEntity(ctx, {});
		return;
	}
	const flecs::entity mesh = CreateMesh(
		owner.world(),
		{
			.positions = std::move(positions),
			.indices = std::vector<uint32_t>(indices.begin(), indices.end()),
			.colors = {},
			.uvs = {},
		}
	);
	ReturnEntity(ctx, mesh.add<OwnedBy>(owner));
}

void UpdateImageMethod(IScriptCallContext& ctx) {
	const flecs::entity image = ScriptReceiver(ctx);
	const auto* data = WritableData<ImageData>(image, "UpdateImage");
	if (data == nullptr) {
		return;
	}
	std::vector<uint8_t> rgba = ReadPixels(ctx, 0);
	if (rgba.size() != data->rgba.size()) {
		ecs::Log(image.world())
			.warn("[Script] UpdateImage: {} pixels for a {}x{} image", rgba.size() / 4, data->width, data->height);
		return;
	}
	UpdateImage(image, std::move(rgba));
}

// Replaces one per-vertex array of the receiver mesh through `update` (UpdateMeshUVs, UpdateMeshColors).
template<typename T>
void UpdateVertices(
	const IScriptCallContext& ctx,
	const char* method,
	void (*update)(flecs::entity mesh, std::vector<T> values)
) {
	const flecs::entity mesh = ScriptReceiver(ctx);
	const auto* data = WritableData<MeshData>(mesh, method);
	if (data == nullptr) {
		return;
	}
	std::vector<T> values = ReadScriptArray<T>(ctx, 0);
	if (FitsMesh(mesh, *data, values.size(), method)) {
		update(mesh, std::move(values));
	}
}

void UpdateMeshUVsMethod(IScriptCallContext& ctx) { UpdateVertices<glm::vec2>(ctx, "UpdateMeshUVs", &UpdateMeshUVs); }

void UpdateMeshColorsMethod(IScriptCallContext& ctx) {
	UpdateVertices<glm::vec4>(ctx, "UpdateMeshColors", &UpdateMeshColors);
}

void UpdateMeshMethod(IScriptCallContext& ctx) {
	const flecs::entity mesh = ScriptReceiver(ctx);
	const auto* data = WritableData<MeshData>(mesh, "UpdateMesh");
	if (data == nullptr) {
		return;
	}
	std::vector<glm::vec2> uvs = ReadScriptArray<glm::vec2>(ctx, 0);
	std::vector<glm::vec4> colors = ReadScriptArray<glm::vec4>(ctx, 1);
	if (FitsMesh(mesh, *data, uvs.size(), "UpdateMesh") && FitsMesh(mesh, *data, colors.size(), "UpdateMesh")) {
		UpdateMesh(mesh, std::move(uvs), std::move(colors));
	}
}

// Only an Asset an entity owns, as every script-made one is: a path Asset belongs to its users, and C++ destroys a
// runtime Asset it gave no owner.
void DestroyAssetMethod(IScriptCallContext& ctx) {
	const flecs::entity asset = ScriptReceiver(ctx);
	if (!asset.is_valid()) {
		return;
	}
	if (!asset.has<OwnedBy>(flecs::Wildcard)) {
		ecs::Log(asset.world()).warn("[Script] DestroyAsset: not a runtime Asset an entity owns");
		return;
	}
	asset.destruct();
}

} // namespace

void RegisterRuntimeAssetScripts(const flecs::world& world) {
	if (!ecs::HasSingleton<scripting::ScriptBackendSingleton>(world)) {
		return;
	}
	const auto entity = ScriptValueType::MakeObject(world.component<ScriptEntityRef>());
	const auto integer = ScriptValueType::MakeInt();
	const auto nothing = ScriptValueType::MakeVoid();
	const scripting::ScriptMethodParam pixels{
		.type = ScriptValueType::MakeArray(world.component<core::Rgba>()),
		.name = "pixels"
	};
	const scripting::ScriptMethodParam uvs{
		.type = ScriptValueType::MakeArray(world.component<glm::vec2>()),
		.name = "uvs"
	};
	const scripting::ScriptMethodParam colors{
		.type = ScriptValueType::MakeArray(world.component<glm::vec4>()),
		.name = "colors"
	};

	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "CreateImage",
		 .return_type = entity,
		 .params = {{.type = integer, .name = "width"}, {.type = integer, .name = "height"}, pixels}},
		&CreateImageMethod
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "CreateMesh",
		 .return_type = entity,
		 .params =
			 {{.type = ScriptValueType::MakeArray(world.component<glm::vec3>()), .name = "positions"},
			  {.type = ScriptValueType::MakeArray(flecs::I32), .name = "indices"}}},
		&CreateMeshMethod
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "UpdateImage", .return_type = nothing, .params = {pixels}},
		&UpdateImageMethod
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "UpdateMeshUVs", .return_type = nothing, .params = {uvs}},
		&UpdateMeshUVsMethod
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "UpdateMeshColors", .return_type = nothing, .params = {colors}},
		&UpdateMeshColorsMethod
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "UpdateMesh", .return_type = nothing, .params = {uvs, colors}},
		&UpdateMeshMethod
	);
	scripting::RegisterEntityMethodForScripts(
		world,
		{.name = "DestroyAsset", .return_type = nothing, .params = {}},
		&DestroyAssetMethod
	);
}

} // namespace engine::assets
