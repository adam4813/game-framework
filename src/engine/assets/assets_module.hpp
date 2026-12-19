#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <flecs.h>

#include "assets_components.hpp"
#include "engine/window/window.hpp"

namespace engine::assets {

// Asset module: owns the AssetRegistry singleton and the `assets` root entity, and makes texture, mesh, animation-set,
// shader, sound and music Assets (ADR 0012).
class AssetModule {
public:
	explicit AssetModule(const flecs::world& world);
};

// The texture Asset for `path`: the one already loaded for that path, or a new one under the `assets` root holding the
// file decoded on the CPU (ImageData). A file that fails to load still gets its Asset, with no pixels, so the path
// resolves to one entity and logs once. An empty path returns an invalid entity.
//
// The Asset lives while Asset Role pairs target it: `material.add<render::Albedo>(LoadTexture(world, path))`. It is
// destroyed at the start of the Frame after the last pair goes, unless a new pair targets it first; one no pair ever
// targets stays until the world ends.
[[nodiscard]] flecs::entity LoadTexture(const flecs::world& world, std::string_view path);

// The mesh Asset for the model file at `path`, made on first use like LoadTexture by the glTF importer
// (gltf_importer.hpp): its MeshAsset, MeshBounds and MeshParts. Each glTF material a part uses becomes a material Asset
// at "<file>#material/<name>" (its index when unnamed) holding render::Material and its texture Asset Role pairs, and
// the mesh holds it through a PartMaterial pair; each image those use is a texture Asset, at "<file>#image/<index>" when
// embedded, at its own path (shared with LoadTexture) when not. The RaylibRenderer still loads the model itself, by
// this Asset's AssetPath. A file that fails to load still gets its Asset, with empty bounds and no parts or MeshAsset,
// and logs why once. An empty path returns an invalid entity. `user.add<render::UseMesh>(LoadMesh(world, path))`.
[[nodiscard]] flecs::entity LoadMesh(const flecs::world& world, std::string_view path);

// The animation-set Asset for the clips of the model file at `path`, made on first use like LoadTexture: its
// AnimationClips (names, durations and channels) read by the glTF importer. A mesh and an animation set of one file are two Assets. A file with no
// clips still gets its Asset, with none, and logs once. An empty path returns an invalid entity.
// `user.add<animation::UseAnimationSet>(LoadAnimationSet(world, path))`.
[[nodiscard]] flecs::entity LoadAnimationSet(const flecs::world& world, std::string_view path);

// The Surface Shader Asset for the shader file at `path` (ADR 0013), made on first use like LoadTexture. It holds its
// AssetPath and its SurfaceInterface, read from the shaders.json beside the file (ReadSurfaceInterface). The WebGPU
// Renderer compiles the file; the raylib one draws every material with its built-in shaders. An empty path returns an
// invalid entity.
// `material.add<render::UseShader>(LoadSurfaceShader(world, path))`.
[[nodiscard]] flecs::entity LoadSurfaceShader(const flecs::world& world, std::string_view path);

// (Re)reads Surface Shader Asset `shader`'s SurfaceInterface from the shaders.json beside its file: its entry for the
// file's name. Bumps the version when the entry changed. When the manifest can't be read or doesn't list the file, it
// logs why and removes the interface, and the shader's draws come out magenta. Level JSON's "shader" calls it each
// load, so an edited manifest takes effect when the scene is loaded again. A texture role it would have to make on a
// stage (SurfaceTextureRole) leaves the interface unset and is logged; the next level load reads it again.
void ReadSurfaceInterface(flecs::entity shader);

// The Asset Role a surface shader's own texture `name` is bound through, made (and registered as an exclusive Asset
// Role) on first use: the relationship entity `SurfaceRole::<name>`. `material.add(SurfaceTextureRole(world, "noise"),
// LoadTexture(world, path))`. Registering a role makes observers, which a stage or a read-only world can't: there an
// unknown name returns an invalid entity. Levels (and script OnInit) load on the real world, so they make every role.
[[nodiscard]] flecs::entity SurfaceTextureRole(const flecs::world& world, std::string_view name);

// The sound / music Asset for the audio file at `path`, made on first use like LoadTexture. It holds only its
// AssetPath: the audio module loads the file and keeps its playback handle on the Asset, freeing it with the Asset. A
// sound and a music track of one file are two Assets. An empty path returns an invalid entity.
// `user.add<audio::UseSound>(LoadSound(world, path))`, `user.add<audio::UseMusic>(LoadMusic(world, path))`.
[[nodiscard]] flecs::entity LoadSound(const flecs::world& world, std::string_view path);
[[nodiscard]] flecs::entity LoadMusic(const flecs::world& world, std::string_view path);

// The path Asset of `type` for `path`, for a module that owns an Asset kind (the font module's LoadFont): the live
// one already made for that path, or a new one under the `assets` root, with AssetKind, AssetPath and AssetUsers,
// that `fill` gives its CPU data. An empty path, or a world with no AssetModule, makes none. The Load functions above
// use it.
[[nodiscard]] flecs::entity LoadPathAsset(
	const flecs::world& world,
	AssetType type,
	std::string_view path,
	const std::function<void(flecs::entity)>& fill
);

// The live path Asset of `type` for `path`, without making one: invalid when none is loaded. A level's "assets" section
// finds the material Asset it edits with it.
[[nodiscard]] flecs::entity FindPathAsset(const flecs::world& world, AssetType type, std::string_view path);

// A new runtime Asset of `type` with no data yet: under the `assets` root when the world has one, with its AssetKind but
// no AssetPath or AssetUsers. Its maker gives it its data and destroys it. CreateImage and CreateMesh use it.
[[nodiscard]] flecs::entity NewRuntimeAsset(const flecs::world& world, AssetType type);

// A runtime image Asset holding `rgba` (width * height * 4 bytes, RGBA8), read through `sampler`: no path, not
// shared, and not destroyed when pairs to it go. Its maker destroys it (`image.destruct()`), which removes the pairs.
// Change its pixels with UpdateImage, its sampler by writing ImageData::sampler.
[[nodiscard]] flecs::entity
CreateImage(const flecs::world& world, int width, int height, std::vector<uint8_t> rgba, TextureSampler sampler = {});

// Replace the pixels of image Asset `image` (same size, RGBA8) and bump its version, so the drawing side uploads them.
void UpdateImage(flecs::entity image, std::vector<uint8_t> rgba);

// A runtime mesh Asset holding `data` (its version restarts at 0), the MeshBounds around its positions and one MeshParts
// part with the same bounds: no path, not shared, and not destroyed when pairs to it go. Its maker destroys it, which
// removes the pairs. Draw it with `user.add<render::UseMesh>(mesh)`; change its colors and UVs with UpdateMeshColors,
// UpdateMeshUVs or UpdateMesh.
[[nodiscard]] flecs::entity CreateMesh(const flecs::world& world, MeshData data);

// Replace the per-vertex texture coordinates / colors of mesh Asset `mesh` and bump its version, so the drawing side
// rewrites them. Same vertex count as the mesh.
void UpdateMeshUVs(flecs::entity mesh, std::vector<glm::vec2> uvs);
void UpdateMeshColors(flecs::entity mesh, std::vector<glm::vec4> colors);

// Replace both in one write, which bumps the version once.
void UpdateMesh(flecs::entity mesh, std::vector<glm::vec2> uvs, std::vector<glm::vec4> colors);

// The generic refcount behind every Asset Role: one more pair targets `asset`, or one fewer. When a path Asset's
// count is still zero at the start of the next Frame it is destroyed. RegisterAssetRole wires them; nothing else should call them.
void CountAssetUser(const flecs::world& world, flecs::entity_t asset);
void ReleaseAssetUser(const flecs::world& world, flecs::entity_t asset);

// How many Assets one entity's pairs of a role may target at once.
enum class RoleTargets {
	One,  // exclusive: a new pair replaces the old one (every role a user sets: Albedo, UseMesh, ...)
	Many, // one pair per Asset (a mesh Asset's PartMaterial pairs)
};

// Make `Role` (a type, or the `role` entity) an Asset Role: a relationship (exclusive unless `targets` is Many) that
// prefab instances inherit, tagged AssetRole, whose pairs count as users of their target (CountAssetUser /
// ReleaseAssetUser). Call it in the owning module's constructor, before any pair of the role exists (a role made at
// runtime, SurfaceTextureRole, registers itself when made). Observer names are "Count<Role>Users" /
// "Release<Role>Users", in the current scope. Deleting the target removes the pairs (Flecs' default OnDeleteTarget: Remove).
void RegisterAssetRole(const flecs::world& world, flecs::entity role, RoleTargets targets = RoleTargets::One);

template<typename Role>
void RegisterAssetRole(const flecs::world& world, const RoleTargets targets = RoleTargets::One) {
	RegisterAssetRole(world, world.component<Role>(), targets);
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

// Point `user`'s `Role` at the path Asset for `path`; an empty path removes the role. The role names its own loader:
// `struct Albedo { static constexpr auto kLoad = &assets::LoadTexture; };`.
template<typename Role>
void UsePath(const flecs::entity user, const std::string_view path) {
	Use<Role>(user, Role::kLoad(user.world(), path));
}

// The AssetPath of the Asset `user`'s `Role` points at, inherited pairs included; empty when it points at none or at a
// runtime Asset. What the script getters (GetAlbedo, GetMesh, ...) return.
template<typename Role>
[[nodiscard]] std::string PathOf(const flecs::entity user) {
	const flecs::entity asset = user.template target<Role>();
	const auto* path = asset.is_valid() ? asset.template try_get<AssetPath>() : nullptr;
	return path != nullptr ? path->path : std::string{};
}

// Resolve a relative asset path to an absolute path by prefixing the AssetRoot.
// Empty paths stay empty. Centralizes asset path resolution to avoid duplicating the pattern
// across data loaders (level, tilemap) and scene setup code.
[[nodiscard]] inline std::string ResolveAsset(const flecs::world& world, const std::string_view rel) {
	if (rel.empty()) {
		return {};
	}
	return world.get<window::AssetRoot>().path + "/" + std::string{rel};
}

} // namespace engine::assets
