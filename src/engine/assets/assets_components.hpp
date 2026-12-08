#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/platform/platform.hpp"

// Central asset ownership data (ADR 0012). Textures, meshes, animation sets and shaders are Asset entities: unnamed
// entities under the `assets` root, holding their CPU data, found by path through AssetRegistry, and used through Asset
// Role pairs. Sounds and music still go through the registry's int-handle refcounts until they become Assets too.
namespace engine::assets {

// Kinds of loadable assets. Keys AssetRegistry's maps, so a mesh and an animation set sharing a path never collide,
// and selects the platform loader for the kinds that still use int handles (Sound, Music).
enum class AssetType : int {
	Texture,
	Sound,
	Mesh,
	Music,
	Animation, // the skeletal animation clips of a model file
	Shader,
	Font, // a font file's metrics (the font module)
};

// The file an Asset was loaded from. Only a path Asset has one; it is shared by everything that names that path and
// destroyed when the last Asset Role pair targeting it goes. A runtime Asset (CreateImage, CreateMesh) has none and
// belongs to whoever made it.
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
// its file failed to load. Writing the pixels and bumping `version` is how a runtime image changes (UpdateImage); the
// drawing side uploads a version it hasn't seen. `sampler` is how the image is read: a file texture is Mipmapped, a
// runtime one Nearest unless its maker says otherwise. Writing it needs no version bump; the drawing side uploads the
// image afresh when it differs from the one it used.
struct ImageData {
	int width{0};
	int height{0};
	uint32_t version{0};
	std::vector<uint8_t> rgba;
	platform::TextureSampler sampler{};
};

// A runtime mesh Asset's vertices on the CPU (CreateMesh): positions, triangle indices into them, and per-vertex
// colors (RGBA, 0..1) and texture coordinates. Colors and UVs shorter than positions default to opaque white and
// (0, 0). Writing the colors or UVs and bumping `version` is how the mesh changes (UpdateMeshColors, UpdateMeshUVs);
// the drawing side rewrites its copy for a version it hasn't seen. Positions and indices are fixed for the mesh's
// life: a new shape is a new mesh. At most kMaxMeshVertices vertices; CreateMesh logs a mesh that won't draw.
inline constexpr size_t kMaxMeshVertices = 65536; // 16-bit indices on the drawing side
struct MeshData {
	std::vector<glm::vec3> positions;
	std::vector<uint32_t> indices;
	std::vector<glm::vec4> colors;
	std::vector<glm::vec2> uvs;
	uint32_t version{0};
};

// A mesh Asset's local bounds: the box around every triangle of its model file, with the file's node transforms
// applied, in the model's own frame (before the entity's WorldTransform). Read on the CPU with cgltf, so a headless
// world knows them; a runtime mesh's are the box around its positions. Empty (min == max == 0) when the file failed to
// load or holds no triangles.
struct MeshBounds {
	glm::vec3 min{0.0F};
	glm::vec3 max{0.0F};

	[[nodiscard]] bool Empty() const { return min == max; }
};

// One clip of an animation set: its name and length in seconds.
struct AnimationClip {
	std::string name;
	float duration{0.0F};
};

// An animation-set Asset's clips, in file order, read from the model file on the CPU with cgltf. A duration may differ
// by under a Frame from the drawing side's, which counts whole frames. Empty when the file failed to load or holds no
// animations.
struct AnimationClips {
	std::vector<AnimationClip> clips;
};

// A shader Asset's stage files, relative to the platform's shader directory. Its AssetPath is the stages written as
// "type:path" joined by ';' (LoadShader), so one stage list is one Asset.
struct ShaderSource {
	std::vector<platform::ShaderStage> stages;
};

// Tracks a single loaded int-handle asset's reference count. The platform backend owns the handle;
// we just track how many logical references exist so we can unload when the count reaches zero.
struct RefCountedAsset {
	int refCount{0};
	int handle{-1}; // platform handle from the first load; the platform dedups, so it stays valid while refCount > 0
};

// Central asset ownership singleton, set on the world by AssetModule.
// - `root` is the entity every Asset is a child of, outside every scene.
// - `entities` maps "<type>:<path>" to that path's Asset entity (textures, meshes, animation sets, shaders).
// - `refCounts` tracks how many logical owners requested each int-handle "<type>:<path>" asset (sounds, music).
//   When the count reaches zero, the platform resource is unloaded.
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
