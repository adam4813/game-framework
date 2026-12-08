#include "assets_module.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include "engine/ecs/ecs.hpp"
#include "engine/ecs/opaque_containers.hpp"
#include "engine/platform/platform.hpp"

namespace engine::assets {

namespace {

// The kinds that are Asset entities rather than int handles.
constexpr AssetType kEntityAssetTypes[] =
	{AssetType::Texture, AssetType::Mesh, AssetType::Animation, AssetType::Shader};

bool IsEntityAsset(const AssetType type) {
	return std::ranges::find(kEntityAssetTypes, type) != std::end(kEntityAssetTypes);
}

// Compose the cache key so a mesh and an animation set sharing a path never collide.
std::string MakeKey(const AssetType type, const std::string_view path) {
	return std::to_string(static_cast<int>(type)) + ":" + std::string{path};
}

// Route a load to the platform loader of an int-handle kind. Returns the handle, or -1 on failure (or for a kind
// that is an Asset entity). The platform backend deduplicates by path.
int PlatformLoad(platform::Platform* platform, const AssetType type, const std::string_view path) {
	switch (type) {
	case AssetType::Sound: return platform->LoadSound(path);
	case AssetType::Music: return platform->LoadMusic(path);
	default: return -1;
	}
}

// Route an unload to the platform unloader of an int-handle kind.
void PlatformUnload(platform::Platform* platform, const AssetType type, const int handle) {
	switch (type) {
	case AssetType::Sound: platform->UnloadSound(handle); break;
	case AssetType::Music: platform->UnloadMusic(handle); break;
	default: break;
	}
}

// The path Asset of `type` for `path`: the live one already made for it, or a new one under the `assets` root, with
// AssetPath and AssetUsers, that `fill` gives its CPU data. An empty path, or a world with no AssetModule, makes none.
template<typename Fill>
flecs::entity LoadPathAsset(const flecs::world& world, const AssetType type, const std::string_view path, Fill fill) {
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return {};
	}
	const std::string key = MakeKey(type, path);
	const auto& registry = world.get<AssetRegistry>();
	if (const auto it = registry.entities.find(key); it != registry.entities.end() && world.is_alive(it->second)) {
		return world.entity(it->second);
	}
	const flecs::entity asset =
		world.entity().child_of(registry.root).set<AssetPath>({std::string{path}}).set<AssetUsers>({});
	fill(asset);
	world.get_mut<AssetRegistry>().entities[key] = asset.id();
	return asset;
}

// The box around `positions`; empty when there are none.
MeshBounds BoundsOf(const std::vector<glm::vec3>& positions) {
	if (positions.empty()) {
		return {};
	}
	MeshBounds bounds{.min = positions.front(), .max = positions.front()};
	for (const glm::vec3& p : positions) {
		bounds.min = glm::min(bounds.min, p);
		bounds.max = glm::max(bounds.max, p);
	}
	return bounds;
}

} // namespace

AssetModule::AssetModule(const flecs::world& world) {
	world.component<AssetRegistry>();
	world.component<AssetRole>();
	world.component<AssetPath>().member<std::string>("path");
	world.component<AssetUsers>().member<int>("count");
	world.component<AssetUnused>();
	world.component<platform::TextureFilter>()
		.constant("Nearest", platform::TextureFilter::Nearest)
		.constant("Linear", platform::TextureFilter::Linear)
		.constant("Mipmapped", platform::TextureFilter::Mipmapped);
	world.component<platform::TextureWrap>()
		.constant("Repeat", platform::TextureWrap::Repeat)
		.constant("Clamp", platform::TextureWrap::Clamp);
	world.component<platform::TextureSampler>().member<platform::TextureFilter>("filter").member<platform::TextureWrap>(
		"wrap"
	);
	// The pixels and vertices stay out of reflection: the Explorer and REST API would otherwise list every byte.
	world.component<ImageData>()
		.member("width", &ImageData::width)
		.member("height", &ImageData::height)
		.member("version", &ImageData::version)
		.member("sampler", &ImageData::sampler);
	world.component<MeshData>().member("version", &MeshData::version);
	world.component<MeshBounds>().member<glm::vec3>("min").member<glm::vec3>("max");
	world.component<AnimationClip>().member<std::string>("name").member<float>("duration");
	ecs::RegisterVector<AnimationClip>(world);
	world.component<AnimationClips>().member<std::vector<AnimationClip>>("clips");
	world.component<platform::ShaderStage>().member<std::string>("type").member<std::string>("path");
	ecs::RegisterVector<platform::ShaderStage>(world);
	world.component<ShaderSource>().member<std::vector<platform::ShaderStage>>("stages");

	// The root sits outside the module's scope, and outside every scene, so no scene's Unload destroys an Asset.
	const flecs::entity previous = world.set_scope(0);
	const flecs::entity root = world.entity("assets");
	world.set_scope(previous);
	world.set<AssetRegistry>({.root = root.id()});

	// A destroyed path Asset leaves the path map, so the next Load of its path makes a new one. The Asset doesn't say
	// its kind, so each kind's key for the path is checked against it.
	world.observer<const AssetPath>("ForgetAssetPath")
		.event(flecs::OnRemove)
		.each([](const flecs::entity asset, const AssetPath& path) {
			if (!ecs::HasSingleton<AssetRegistry>(asset.world())) {
				return;
			}
			auto& entities = asset.world().get_mut<AssetRegistry>().entities;
			for (const AssetType type : kEntityAssetTypes) {
				if (const auto it = entities.find(MakeKey(type, path.path));
					it != entities.end() && it->second == asset.id()) {
					entities.erase(it);
				}
			}
		});

	// The destroy half of ReleaseAssetUser. Deferred like the command that added the tag, so it sees every pair
	// added in the same batch: an Asset taken up again keeps living.
	world.observer<>("DestroyUnusedAsset").with<AssetUnused>().event(flecs::OnAdd).each([](const flecs::entity asset) {
		const auto* users = asset.try_get<AssetUsers>();
		if (users != nullptr && users->count > 0) {
			asset.remove<AssetUnused>();
			return;
		}
		asset.destruct();
	});
	ecs::Log(world).info("[AssetModule] Registered asset registry");
}

flecs::entity LoadTexture(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Texture, path, [&](const flecs::entity texture) {
		ImageData image;
		if (auto decoded = platform::DecodeImageFile(path)) {
			image = {
				.width = decoded->width,
				.height = decoded->height,
				.version = 0,
				.rgba = std::move(decoded->rgba),
				.sampler = {.filter = platform::TextureFilter::Mipmapped, .wrap = platform::TextureWrap::Repeat},
			};
		}
		else {
			ecs::Log(world).warn("[AssetModule] Failed to load texture '{}'", path);
		}
		texture.set<ImageData>(std::move(image));
	});
}

flecs::entity LoadMesh(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Mesh, path, [&](const flecs::entity mesh) {
		const MeshBounds bounds = BoundsOf(platform::LoadGltfGeometry(std::string{path}).positions);
		if (bounds.Empty()) {
			ecs::Log(world).warn("[AssetModule] No triangles read from model '{}'", path);
		}
		mesh.set<MeshBounds>(bounds);
	});
}

flecs::entity LoadAnimationSet(const flecs::world& world, const std::string_view path) {
	return LoadPathAsset(world, AssetType::Animation, path, [&](const flecs::entity set) {
		AnimationClips clips;
		for (auto& clip : platform::LoadGltfClips(std::string{path})) {
			clips.clips.push_back({.name = std::move(clip.name), .duration = clip.duration});
		}
		if (clips.clips.empty()) {
			ecs::Log(world).warn("[AssetModule] No animation clips read from '{}'", path);
		}
		set.set<AnimationClips>(std::move(clips));
	});
}

namespace {

// The AssetPath of the shader Asset for `stages`: each stage as "type:path", joined by ';'.
std::string ShaderKey(const std::vector<platform::ShaderStage>& stages) {
	std::string key;
	for (const auto& stage : stages) {
		key += (key.empty() ? "" : ";") + stage.type + ":" + stage.path;
	}
	return key;
}

} // namespace

flecs::entity LoadShader(const flecs::world& world, const std::vector<platform::ShaderStage>& stages) {
	return LoadPathAsset(world, AssetType::Shader, ShaderKey(stages), [&](const flecs::entity shader) {
		shader.set<ShaderSource>({.stages = stages});
	});
}

namespace {

// A new runtime Asset: under the `assets` root when the world has one, with no AssetPath or AssetUsers.
flecs::entity NewRuntimeAsset(const flecs::world& world) {
	const flecs::entity asset = world.entity();
	if (ecs::HasSingleton<AssetRegistry>(world)) {
		asset.child_of(world.get<AssetRegistry>().root);
	}
	return asset;
}

} // namespace

flecs::entity CreateImage(
	const flecs::world& world,
	const int width,
	const int height,
	std::vector<uint8_t> rgba,
	const platform::TextureSampler sampler
) {
	return NewRuntimeAsset(world).set<ImageData>(
		{.width = width, .height = height, .version = 0, .rgba = std::move(rgba), .sampler = sampler}
	);
}

void UpdateImage(const flecs::entity image, std::vector<uint8_t> rgba) {
	auto& data = image.get_mut<ImageData>();
	data.rgba = std::move(rgba);
	++data.version;
}

flecs::entity CreateMesh(const flecs::world& world, MeshData data) {
	if (data.positions.empty() || data.indices.empty() || data.positions.size() > kMaxMeshVertices) {
		ecs::Log(world).warn(
			"[AssetModule] Runtime mesh with {} vertices and {} indices won't draw: it needs 1 to {} vertices and some "
			"indices",
			data.positions.size(),
			data.indices.size(),
			kMaxMeshVertices
		);
	}
	const MeshBounds bounds = BoundsOf(data.positions);
	data.version = 0;
	return NewRuntimeAsset(world).set<MeshBounds>(bounds).set<MeshData>(std::move(data));
}

void UpdateMeshUVs(const flecs::entity mesh, std::vector<glm::vec2> uvs) {
	auto& data = mesh.get_mut<MeshData>();
	data.uvs = std::move(uvs);
	++data.version;
}

void UpdateMeshColors(const flecs::entity mesh, std::vector<glm::vec4> colors) {
	auto& data = mesh.get_mut<MeshData>();
	data.colors = std::move(colors);
	++data.version;
}

void CountAssetUser(const flecs::world& world, const flecs::entity_t asset) {
	if (auto* users = world.entity(asset).try_get_mut<AssetUsers>()) {
		++users->count;
	}
}

void ReleaseAssetUser(const flecs::world& world, const flecs::entity_t asset) {
	// World teardown deletes everything anyway; an Asset may already be gone.
	if (ecs_is_fini(ecs_get_world(world.c_ptr())) || !world.is_alive(asset)) {
		return;
	}
	const flecs::entity entity = world.entity(asset);
	auto* users = entity.try_get_mut<AssetUsers>();
	if (users == nullptr || --users->count > 0) {
		return;
	}
	if (entity.has<AssetPath>()) {
		entity.add<AssetUnused>(); // DestroyUnusedAsset destroys it unless a user returns first
	}
}

// Acquire increments the reference count for a "<type>:<path>" key. On first acquire,
// loads through the platform and remembers the handle; a failed load is remembered too, so later
// Acquires of that key return -1 without retrying. Returns the platform handle.
int Acquire(const flecs::world& world, const AssetType type, const std::string_view path) {
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return -1;
	}
	if (IsEntityAsset(type)) {
		ecs::Log(world).error("[AssetModule] '{}' is an Asset entity kind: use its Load function, not Acquire", path);
		return -1;
	}
	auto& registry = world.get_mut<AssetRegistry>();
	const std::string key = MakeKey(type, path);

	if (const auto it = registry.refCounts.find(key); it != registry.refCounts.end()) {
		++it->second.refCount;
		return it->second.handle;
	}
	if (registry.failed.contains(key)) {
		return -1; // Already failed once: no retry, no repeated warning
	}

	// First acquire: load through the platform and remember the handle (or the failure)
	auto* platform = world.get<platform::PlatformRef>().ptr;
	const int handle = PlatformLoad(platform, type, path);
	if (handle < 0) {
		ecs::Log(world).warn("[AssetModule] Failed to load asset '{}'", path);
		registry.failed.insert(key);
		return -1;
	}
	registry.refCounts[key] = {.refCount = 1, .handle = handle};
	return handle;
}

void ClearFailedAssets(const flecs::world& world) {
	if (world.has<AssetRegistry>()) {
		world.get_mut<AssetRegistry>().failed.clear();
	}
}

// Get the handle for an asset without affecting refcounts. Returns -1 if not loaded.
int Get(const flecs::world& world, const AssetType type, const std::string_view path) {
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return -1;
	}
	const auto& registry = world.get<AssetRegistry>();
	const auto it = registry.refCounts.find(MakeKey(type, path));
	return it == registry.refCounts.end() ? -1 : it->second.handle;
}

// Release decrements the reference count. When it reaches zero, unloads the platform resource.
void Release(const flecs::world& world, const AssetType type, const std::string_view path) {
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return;
	}
	auto& registry = world.get_mut<AssetRegistry>();
	const std::string key = MakeKey(type, path);
	const auto it = registry.refCounts.find(key);
	if (it == registry.refCounts.end()) {
		return; // Never acquired, nothing to release
	}

	if (--it->second.refCount > 0) {
		return; // Still referenced elsewhere
	}

	// Last reference released; unload through platform
	auto* platform = world.get<platform::PlatformRef>().ptr;
	PlatformUnload(platform, type, it->second.handle);
	registry.refCounts.erase(it);
}

int RegisterAlias(
	const flecs::world& world,
	const std::string_view id,
	const AssetType type,
	const std::string_view path
) {
	if (!ecs::HasSingleton<AssetRegistry>(world)) {
		return -1;
	}
	const int handle = Acquire(world, type, path);
	if (handle >= 0) {
		auto& registry = world.get_mut<AssetRegistry>();
		const std::string id_str{id};
		const std::string key = MakeKey(type, path);
		// Release the id's previous target if it had one
		if (const auto existing = registry.aliases.find(id_str); existing != registry.aliases.end()) {
			Release(world, type, existing->second.substr(existing->second.find(':') + 1));
		}
		registry.aliases[id_str] = key;
	}
	return handle;
}

int Find(const flecs::world& world, const std::string_view id) {
	if (!ecs::HasSingleton<AssetRegistry>(world)) {
		return -1;
	}
	const auto& registry = world.get<AssetRegistry>();
	const auto alias = registry.aliases.find(std::string{id});
	if (alias == registry.aliases.end()) {
		return -1;
	}
	// Extract type and path from the key "<type>:<path>"
	const auto& key = alias->second;
	const size_t colon = key.find(':');
	if (colon == std::string::npos) {
		return -1;
	}
	const int type_int = std::stoi(key.substr(0, colon));
	const auto type = static_cast<AssetType>(type_int);
	const auto path = key.substr(colon + 1);
	// Acquire ensures the asset is loaded and increments refcount
	return Acquire(world, type, path);
}

} // namespace engine::assets
