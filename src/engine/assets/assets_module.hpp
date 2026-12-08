#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <flecs.h>

#include "assets_components.hpp"
#include "engine/platform/platform.hpp"

namespace engine::assets {

// Asset module: owns the AssetRegistry singleton and the `assets` root entity, makes texture, mesh, animation-set and
// shader Assets (ADR 0012), and keeps the reference-counted int-handle API over the platform's sound/music loaders.
class AssetModule {
public:
	explicit AssetModule(const flecs::world& world);
};

// The texture Asset for `path`: the one already loaded for that path, or a new one under the `assets` root holding the
// file decoded on the CPU (ImageData). A file that fails to load still gets its Asset, with no pixels, so the path
// resolves to one entity and logs once. An empty path returns an invalid entity.
//
// The Asset lives while Asset Role pairs target it: `material.add<render::Albedo>(LoadTexture(world, path))`. It is
// destroyed when the last pair goes; one no pair ever targets stays until the world ends.
[[nodiscard]] flecs::entity LoadTexture(const flecs::world& world, std::string_view path);

// The mesh Asset for the model file at `path`, made on first use like LoadTexture: its MeshBounds read from the file
// on the CPU. The drawing side loads the model itself, by this Asset's AssetPath. A file that fails to load still gets
// its Asset, with empty bounds, and logs once. An empty path returns an invalid entity.
// `user.add<render::UseMesh>(LoadMesh(world, path))`.
[[nodiscard]] flecs::entity LoadMesh(const flecs::world& world, std::string_view path);

// The animation-set Asset for the clips of the model file at `path`, made on first use like LoadTexture: its
// AnimationClips read from the file on the CPU. A mesh and an animation set of one file are two Assets. A file with no
// clips still gets its Asset, with none, and logs once. An empty path returns an invalid entity.
// `user.add<animation::UseAnimationSet>(LoadAnimationSet(world, path))`.
[[nodiscard]] flecs::entity LoadAnimationSet(const flecs::world& world, std::string_view path);

// The shader Asset for `stages` (paths relative to the platform's shader directory), made on first use like
// LoadTexture and holding them as ShaderSource. The drawing side compiles it. No stages returns an invalid entity.
// `material.add<render::UseShader>(LoadShader(world, stages))`.
[[nodiscard]] flecs::entity LoadShader(const flecs::world& world, const std::vector<platform::ShaderStage>& stages);

// The path Asset of `type` for `path`, for a module that owns an Asset kind (the font module's LoadFont): the live
// one already made for that path, or a new one under the `assets` root, with AssetPath and AssetUsers, that `fill`
// gives its CPU data. An empty path, or a world with no AssetModule, makes none. The Load functions above use it.
[[nodiscard]] flecs::entity LoadPathAsset(
	const flecs::world& world,
	AssetType type,
	std::string_view path,
	const std::function<void(flecs::entity)>& fill
);

// A new runtime Asset with no data yet: under the `assets` root when the world has one, with no AssetPath or
// AssetUsers. Its maker gives it its data and destroys it. CreateImage and CreateMesh use it.
[[nodiscard]] flecs::entity NewRuntimeAsset(const flecs::world& world);

// A runtime image Asset holding `rgba` (width * height * 4 bytes, RGBA8), read through `sampler`: no path, not
// shared, and not destroyed when pairs to it go. Its maker destroys it (`image.destruct()`), which removes the pairs.
// Change its pixels with UpdateImage, its sampler by writing ImageData::sampler.
[[nodiscard]] flecs::entity CreateImage(
	const flecs::world& world,
	int width,
	int height,
	std::vector<uint8_t> rgba,
	platform::TextureSampler sampler = {}
);

// Replace the pixels of image Asset `image` (same size, RGBA8) and bump its version, so the drawing side uploads them.
void UpdateImage(flecs::entity image, std::vector<uint8_t> rgba);

// A runtime mesh Asset holding `data` (its version restarts at 0) and the MeshBounds around its positions: no path, not
// shared, and not destroyed when pairs to it go. Its maker destroys it, which removes the pairs. Draw it with
// `user.add<render::UseMesh>(mesh)`; change its colors and UVs with UpdateMeshColors / UpdateMeshUVs.
[[nodiscard]] flecs::entity CreateMesh(const flecs::world& world, MeshData data);

// Replace the per-vertex texture coordinates / colors of mesh Asset `mesh` and bump its version, so the drawing side
// rewrites them. Same vertex count as the mesh.
void UpdateMeshUVs(flecs::entity mesh, std::vector<glm::vec2> uvs);
void UpdateMeshColors(flecs::entity mesh, std::vector<glm::vec4> colors);

// The generic refcount behind every Asset Role: one more pair targets `asset`, or one fewer. When a path Asset's
// count reaches zero it is destroyed. RegisterAssetRole wires them; nothing else should call them.
void CountAssetUser(const flecs::world& world, flecs::entity_t asset);
void ReleaseAssetUser(const flecs::world& world, flecs::entity_t asset);

// Make `Role` an Asset Role: an exclusive relationship (one Asset per role per entity) that prefab instances inherit,
// tagged AssetRole, whose pairs count as users of their target (CountAssetUser / ReleaseAssetUser). Call it in the
// owning module's constructor, before any pair of the role exists. Observer names are "Count<Role>Users" /
// "Release<Role>Users". Deleting the target removes the pairs (Flecs' default OnDeleteTarget: Remove).
template<typename Role>
void RegisterAssetRole(const flecs::world& world) {
	world.component<AssetRole>();
	const auto role = world.component<Role>();
	role.add(flecs::Exclusive);
	role.add(flecs::OnInstantiate, flecs::Inherit);
	role.template add<AssetRole>();
	const std::string name{role.name()};
	// Self only: an instance inheriting a prefab's pair adds no user; the prefab's own pair is the one counted.
	world.observer(("Count" + name + "Users").c_str())
		.template with<Role>(flecs::Wildcard)
		.self()
		.event(flecs::OnAdd)
		.each([](flecs::iter& it, size_t) { CountAssetUser(it.world(), it.pair(0).second()); });
	world.observer(("Release" + name + "Users").c_str())
		.template with<Role>(flecs::Wildcard)
		.self()
		.event(flecs::OnRemove)
		.each([](flecs::iter& it, size_t) { ReleaseAssetUser(it.world(), it.pair(0).second()); });
}

// Point `user`'s `Role` at `asset`, replacing the one it had. An invalid `asset` (what a Load function returns for an
// empty path) removes the role. This is what level JSON's asset fields and the script bindings call.
template<typename Role>
void Use(const flecs::entity user, const flecs::entity asset) {
	if (!asset) {
		user.template remove<Role>(flecs::Wildcard);
		return;
	}
	user.template add<Role>(asset);
}

// Point `user`'s `Role` at the texture Asset for `path` (LoadTexture); an empty path removes the role.
template<typename Role>
void UseTexture(const flecs::entity user, const std::string_view path) {
	Use<Role>(user, LoadTexture(user.world(), path));
}

// The AssetPath of the Asset `user`'s `Role` points at, inherited pairs included; empty when it points at none or at a
// runtime Asset. What the script getters (GetAlbedo, GetMesh, ...) return.
template<typename Role>
[[nodiscard]] std::string PathOf(const flecs::entity user) {
	const flecs::entity asset = user.template target<Role>();
	const auto* path = asset.is_valid() ? asset.template try_get<AssetPath>() : nullptr;
	return path != nullptr ? path->path : std::string{};
}

// Acquire an asset by path: loads it through the platform on first request (or returns the cached
// handle) and increments its reference count. Returns the platform handle, or -1 on failure. An
// empty path returns -1 without touching the registry.
int Acquire(const flecs::world& world, AssetType type, std::string_view path);

// Forget every remembered load failure so the next Acquire of those paths tries the platform again
// (a file added while running, hot reload). Loaded assets are unaffected.
void ClearFailedAssets(const flecs::world& world);

// Look up an already-loaded asset by path without loading or changing its reference count.
// Returns the platform handle, or -1 if it is not loaded.
[[nodiscard]] int Get(const flecs::world& world, AssetType type, std::string_view path);

// Release one reference to an asset previously acquired by path. When the last reference is
// released the underlying platform resource is unloaded. No-op for unknown paths.
void Release(const flecs::world& world, AssetType type, std::string_view path);

// Bind a stable string id to a path and acquire it. Later code resolves the id with Find.
// Returns the platform handle (-1 on failure).
int RegisterAlias(const flecs::world& world, std::string_view id, AssetType type, std::string_view path);

// Resolve a previously registered alias id to its platform handle. Returns -1 if unknown.
[[nodiscard]] int Find(const flecs::world& world, std::string_view id);

// Convenience wrappers around Acquire for each int-handle asset kind. Textures, meshes, animation sets and shaders are
// Assets: see LoadTexture, LoadMesh, LoadAnimationSet and LoadShader.
inline int LoadSound(const flecs::world& world, const std::string_view path) {
	return Acquire(world, AssetType::Sound, path);
}
inline int LoadMusic(const flecs::world& world, const std::string_view path) {
	return Acquire(world, AssetType::Music, path);
}

// Register the standard resolve/release observers for a "path asset" component T — any component
// with a `std::string path` and `int handle`. Observer names are "Resolve<Component>" /
// "Release<Component>".
//
// - A non-empty `path` is a registry-loaded asset: on set its handle is acquired (deduplicated and
//   ref-counted); on remove one reference is released, unloading the resource with the last one.
// - An empty `path` means "a handle you own": on set the component keeps the `handle` it was given
//   and nothing is acquired; on remove nothing is released. Whoever created the handle frees it.
//
// To swap a path-loaded asset for an owned handle, remove the component, then set it. Setting over
// an existing component fires only OnSet, so the old path's reference would never be released.
template<typename T>
void RegisterPathAsset(const flecs::world& world, const AssetType type) {
	const std::string name{world.component<T>().name()};
	world.observer<T>(("Resolve" + name).c_str())
		.event(flecs::OnSet)
		.each([type](const flecs::iter& it, size_t, T& asset) {
			if (asset.path.empty()) {
				return;
			}
			asset.handle = Acquire(it.world(), type, asset.path);
		});
	world.observer<T>(("Release" + name).c_str())
		.event(flecs::OnRemove)
		.each([type](const flecs::iter& it, size_t, const T& asset) {
			if (!asset.path.empty()) {
				Release(it.world(), type, asset.path);
			}
		});
}

// Resolve a relative asset path to an absolute path by prefixing the platform asset directory.
// Empty paths stay empty. Centralizes asset path resolution to avoid duplicating the pattern
// across data loaders (level, tilemap) and scene setup code.
[[nodiscard]] inline std::string ResolveAsset(const flecs::world& world, const std::string_view rel) {
	if (rel.empty()) {
		return {};
	}
	return world.get<platform::PlatformRef>().ptr->AssetDirectory() + "/" + std::string{rel};
}

} // namespace engine::assets
