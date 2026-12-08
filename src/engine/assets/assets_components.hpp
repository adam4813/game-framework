#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <flecs.h>

// Central asset ownership data (ADR 0012). Textures are Asset entities: unnamed entities under the `assets` root,
// holding their CPU data, found by path through AssetRegistry, and used through Asset Role pairs. Sounds, music,
// meshes and animation sets still go through the registry's int-handle refcounts until they become Assets too.
namespace engine::assets {

// Kinds of loadable assets. Keys AssetRegistry's maps, so a texture and a mesh sharing a path never collide, and
// selects the platform loader for the kinds that still use int handles.
enum class AssetType : int {
	Texture,
	Sound,
	Mesh,
	Music,
	Animation, // skeletal animation clips of a model file (Platform::LoadSkeletalAnimationSet)
};

// The file an Asset was loaded from. Only a path Asset has one; it is shared by everything that names that path and
// destroyed when the last Asset Role pair targeting it goes. A runtime Asset (CreateImage) has none and belongs to
// whoever made it.
struct AssetPath {
	std::string path;
};

// Tag on a relationship that is an Asset Role, such as render::Albedo. `user.add<Role>(asset)` points at an Asset;
// each pair counts as one user of a path Asset (AssetUsers).
struct AssetRole {};

// How many Asset Role pairs target this Asset. A path Asset is destroyed when it drops to zero.
struct AssetUsers {
	int count{0};
};

// Tag: a path Asset's user count dropped to zero. Its OnAdd observer destroys the Asset if the count is still zero
// when the tag lands, so a user that takes the Asset up again in the same deferred batch keeps it.
struct AssetUnused {};

// An image Asset's pixels on the CPU: RGBA8, row by row from the top, width * height * 4 bytes. Empty (0 x 0) when
// its file failed to load. Writing the pixels and bumping `version` is how a runtime image changes; the drawing side
// uploads a version it hasn't seen.
struct ImageData {
	int width{0};
	int height{0};
	uint32_t version{0};
	std::vector<uint8_t> rgba;
};

// Tracks a single loaded int-handle asset's reference count. The platform backend owns the handle;
// we just track how many logical references exist so we can unload when the count reaches zero.
struct RefCountedAsset {
	int refCount{0};
	int handle{-1}; // platform handle from the first load; the platform dedups, so it stays valid while refCount > 0
};

// Central asset ownership singleton, set on the world by AssetModule.
// - `root` is the entity every Asset is a child of, outside every scene.
// - `entities` maps "<type>:<path>" to that path's Asset entity (textures).
// - `refCounts` tracks how many logical owners requested each int-handle "<type>:<path>" asset (sounds, music,
//   meshes, animation sets). When the count reaches zero, the platform resource is unloaded.
// - `failed` holds the int-handle "<type>:<path>" keys whose load failed. Acquire() of one returns -1 at once,
//   without calling the platform or logging again. Cleared by ClearFailedAssets().
// - `aliases` maps a stable string id (e.g. "ui_click") to "<type>:<path>" so game code can
//   request assets by id without knowing the file layout.
struct AssetRegistry {
	flecs::entity_t root{0};
	std::unordered_map<std::string, flecs::entity_t> entities;  // "<type>:<path>" -> Asset entity
	std::unordered_map<std::string, RefCountedAsset> refCounts; // "<type>:<path>" -> refcount
	std::unordered_set<std::string> failed;                     // keys that failed to load
	std::unordered_map<std::string, std::string> aliases;       // id -> "<type>:<path>" key
};

} // namespace engine::assets
