#include "assets_module.hpp"

#include <string>
#include <utility>

#include "engine/ecs/ecs.hpp"
#include "engine/platform/platform.hpp"

namespace engine::assets {

namespace {

// Compose the cache key so textures, sounds and meshes sharing a path never collide.
std::string MakeKey(const AssetType type, const std::string_view path) {
	return std::to_string(static_cast<int>(type)) + ":" + std::string{path};
}

// Route a load to the correct platform loader. Returns the handle, or -1 on failure.
// The platform backend handles deduplication via g_sound_paths, g_model_paths.
int PlatformLoad(platform::Platform* platform, const AssetType type, const std::string_view path) {
	switch (type) {
	case AssetType::Texture: return -1; // textures are Asset entities (LoadTexture), not handles
	case AssetType::Sound: return platform->LoadSound(path);
	case AssetType::Mesh: return platform->LoadMesh(path);
	case AssetType::Music: return platform->LoadMusic(path);
	case AssetType::Animation: return platform->LoadSkeletalAnimationSet(path);
	}
	return -1;
}

// Route an unload to the correct platform unloader.
void PlatformUnload(platform::Platform* platform, const AssetType type, const int handle) {
	switch (type) {
	case AssetType::Texture: break;
	case AssetType::Sound: platform->UnloadSound(handle); break;
	case AssetType::Mesh: platform->UnloadMesh(handle); break;
	case AssetType::Music: platform->UnloadMusic(handle); break;
	case AssetType::Animation: platform->UnloadSkeletalAnimationSet(handle); break;
	}
}

} // namespace

AssetModule::AssetModule(const flecs::world& world) {
	world.component<AssetRegistry>();
	world.component<AssetRole>();
	world.component<AssetPath>().member<std::string>("path");
	world.component<AssetUsers>().member<int>("count");
	world.component<AssetUnused>();
	// The pixels stay out of reflection: the Explorer and REST API would otherwise list every byte.
	world.component<ImageData>()
		.member("width", &ImageData::width)
		.member("height", &ImageData::height)
		.member("version", &ImageData::version);

	// The root sits outside the module's scope, and outside every scene, so no scene's Unload destroys an Asset.
	const flecs::entity previous = world.set_scope(0);
	const flecs::entity root = world.entity("assets");
	world.set_scope(previous);
	world.set<AssetRegistry>({.root = root.id()});

	// A destroyed path Asset leaves the path map, so the next LoadTexture of its path makes a new one.
	world.observer<const AssetPath>("ForgetAssetPath")
		.event(flecs::OnRemove)
		.each([](const flecs::entity asset, const AssetPath& path) {
			if (!ecs::HasSingleton<AssetRegistry>(asset.world())) {
				return;
			}
			auto& entities = asset.world().get_mut<AssetRegistry>().entities;
			if (const auto it = entities.find(MakeKey(AssetType::Texture, path.path));
				it != entities.end() && it->second == asset.id()) {
				entities.erase(it);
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
	if (path.empty() || !ecs::HasSingleton<AssetRegistry>(world)) {
		return {};
	}
	const std::string key = MakeKey(AssetType::Texture, path);
	const auto& registry = world.get<AssetRegistry>();
	if (const auto it = registry.entities.find(key); it != registry.entities.end() && world.is_alive(it->second)) {
		return world.entity(it->second);
	}

	ImageData image;
	if (auto decoded = platform::DecodeImageFile(path)) {
		image = {.width = decoded->width, .height = decoded->height, .version = 0, .rgba = std::move(decoded->rgba)};
	}
	else {
		ecs::Log(world).warn("[AssetModule] Failed to load texture '{}'", path);
	}
	const flecs::entity texture = world.entity()
									  .child_of(registry.root)
									  .set<AssetPath>({std::string{path}})
									  .set<AssetUsers>({})
									  .set<ImageData>(std::move(image));
	world.get_mut<AssetRegistry>().entities[key] = texture.id();
	return texture;
}

flecs::entity CreateImage(const flecs::world& world, const int width, const int height, std::vector<uint8_t> rgba) {
	const flecs::entity image = world.entity();
	if (ecs::HasSingleton<AssetRegistry>(world)) {
		image.child_of(world.get<AssetRegistry>().root);
	}
	return image.set<ImageData>({.width = width, .height = height, .version = 0, .rgba = std::move(rgba)});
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
	if (type == AssetType::Texture) {
		ecs::Log(world).error("[AssetModule] Textures are Assets: LoadTexture('{}'), not Acquire", path);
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
