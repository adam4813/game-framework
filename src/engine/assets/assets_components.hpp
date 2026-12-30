#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <flecs.h>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_precision.hpp>

#include "engine/gfx/shaders/shader_manifest.hpp"

// Central asset ownership data (ADR 0012). Textures, meshes, animation sets, shaders, sounds and music are Asset
// entities: unnamed entities under the `assets` root, holding their CPU data, found by path through AssetRegistry, and
// used through Asset Role pairs.
namespace engine::assets {

// Kinds of loadable assets. Keys AssetRegistry's path map, so a mesh and an animation set sharing a path never collide.
enum class AssetType : int {
	Texture,
	Sound,
	Mesh,
	Music,
	Animation, // the skeletal animation clips of a model file
	Shader,
	Font,     // a font file's metrics (the font module)
	Material, // one glTF material of a model file, at "<file>#material/<name>"
};

// What kind of Asset an entity is. Every Asset has one, path or runtime, so the drawing side can list them all.
struct AssetKind {
	AssetType type{AssetType::Texture};
};

// The file an Asset was loaded from. Only a path Asset has one; it is shared by everything that names that path and
// destroyed when the last Asset Role pair targeting it goes. A runtime Asset (CreateImage, CreateMesh) has none and
// belongs to whoever made it.
struct AssetPath {
	std::string path;
};

// A Surface Shader Asset's interface (ADR 0013): its entry in the shaders.json beside its file (flags, own textures,
// params with their defaults), and per own texture the Asset Role it's bound through (SurfaceTextureRole), in the
// entry's order. `version` moves when a re-read finds the entry changed, so the Renderer rebuilds the shader. Not
// reflected beyond the version: the entry is the manifest's, read from the file.
struct SurfaceInterface {
	gfx::ManifestEntry entry;
	std::vector<flecs::entity_t> roles;
	uint32_t version{0};
};

// Tag on a relationship that is an Asset Role, such as assets::Albedo. `user.add<Role>(asset)` points at an Asset;
// each pair counts as one user of a path Asset (AssetUsers).
struct AssetRole {};

// How many Asset Role pairs target this Asset. A path Asset left at zero is destroyed at the start of the next Frame.
struct AssetUsers {
	int count{0};
};

// Tag: a path Asset's user count dropped to zero. DestroyUnusedAssets destroys the Asset at the start of the next Frame if
// the count is still zero, so a user that takes the Asset up before then keeps it.
struct AssetUnused {};

// Relationship from a runtime Asset to the entity it is destroyed with: `image.add<OwnedBy>(owner)`. Destroying the
// owner destroys the Asset. A runtime Asset a script makes has one; C++ that destroys its own Assets needs none.
struct OwnedBy {};

// How a texture is read between and past its texels. Default `int` underlying types: an image Asset's sampler is
// reflected, and the serializer reads 4 bytes for every enum.
enum class TextureFilter {
	Nearest,   // the nearest texel, no mip chain: low-res art stays crisp
	Linear,    // bilinear between the four nearest texels, no mip chain
	Mipmapped, // bilinear within the nearest mip level of a built mip chain, as a texture loaded from a file gets
};
enum class TextureWrap {
	Repeat, // past an edge the texture tiles
	Clamp,  // past an edge the edge texel stretches
};
struct TextureSampler {
	TextureFilter filter{TextureFilter::Nearest};
	TextureWrap wrap{TextureWrap::Repeat};

	bool operator==(const TextureSampler&) const = default;
};

// The brightest a texel of an .hdr file gets: about what a half float holds, which is what the GPU is given. color.wgsl's
// kBrightest is the same limit for what a pass writes: change them together.
inline constexpr float kBrightestLight = 65000.0F;

// An image Asset's pixels on the CPU: RGBA8, row by row from the top, width * height * 4 bytes. Empty (0 x 0) when
// its file failed to load. Writing the pixels and bumping `version` is how a runtime image changes (UpdateImage); the
// drawing side uploads a version it hasn't seen. `sampler` is how the image is read: a file texture is Mipmapped, a
// runtime one Nearest unless its maker says otherwise. Writing it needs no version bump; the drawing side uploads the
// image afresh when it differs from the one it used.
//
// A Radiance .hdr file's pixels are in `light` instead, and `rgba` is empty: linear light, 0 to kBrightestLight. Only an
// Environment reads those (render::EnvironmentImage); anything else draws as if it had no texture.
struct ImageData {
	int width{0};
	int height{0};
	uint32_t version{0};
	std::vector<uint8_t> rgba;
	TextureSampler sampler{};
	std::vector<glm::vec3> light{};
};

// A runtime mesh Asset's vertices on the CPU (CreateMesh): positions, triangle indices into them, and per-vertex
// colors (RGBA, 0..1, sRGB-encoded) and texture coordinates. Colors and UVs shorter than positions default to opaque white and
// (0, 0). Writing the colors or UVs and bumping `version` is how the mesh changes (UpdateMeshColors, UpdateMeshUVs, UpdateMesh);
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

// A mesh Asset's local bounds: the box around every triangle of its MeshAsset (static node transforms baked, skinned
// parts in their bind pose), in the model's own frame (before the entity's WorldTransform). Read on the CPU, so a
// headless world knows them; a runtime mesh's are the box around its positions. Empty (min == max == 0) when the file
// failed to load or holds no triangles.
struct MeshBounds {
	glm::vec3 min{0.0F};
	glm::vec3 max{0.0F};

	[[nodiscard]] bool Empty() const { return min == max; }

	// The box around `positions`; empty when there are none.
	[[nodiscard]] static MeshBounds Around(const std::span<const glm::vec3> positions) {
		if (positions.empty()) return {};
		MeshBounds bounds{.min = positions.front(), .max = positions.front()};
		for (const glm::vec3& p : positions) {
			bounds.min = glm::min(bounds.min, p);
			bounds.max = glm::max(bounds.max, p);
		}
		return bounds;
	}
};

// One part (sub-mesh) of a mesh Asset: `index_count` indices from `first_index` of its index list, drawn with one
// material, and the box around its vertices.
struct MeshPart {
	uint32_t first_index{0};
	uint32_t index_count{0};
	// The material Asset (`<file>#material/<name>`) of a model file's part, which the mesh Asset holds through a
	// PartMaterial pair. 0 for a primitive with no glTF material, a runtime mesh's part, and in a world with no render
	// module.
	flecs::entity_t material{0};
	MeshBounds bounds{};
};

// A mesh Asset's parts, in the order the drawing side makes them: for a model file, one per triangle-list primitive of
// each node with a mesh, nodes in file order, then the node's primitives, and after those one per
// strip or fan in the same order; for a runtime mesh, one covering every index. Empty when the model
// file failed to load.
struct MeshParts {
	std::vector<MeshPart> parts;
};

// A joint's local transform relative to its parent joint, as glTF animates it.
struct JointTransform {
	glm::vec3 translation{0.0F};
	glm::quat rotation{1.0F, 0.0F, 0.0F, 0.0F};
	glm::vec3 scale{1.0F};
};

// A model's skeleton, read from the file's first skin, or generated for an animated file with none (a rigid skin,
// gltf_importer.hpp). Every vector has one entry per joint, in the skin's joint order, which is the order JOINTS_0
// indexes.
struct MeshSkin {
	std::vector<std::string> joint_names; // the joint node's name; empty when the node has none
	std::vector<int> parents;             // the parent joint's index, -1 for a root joint
	std::vector<glm::mat4> inverse_binds; // model space to the joint's space in the bind pose
	// The joint node's own transform. A root joint's non-joint ancestors are taken as the identity (the importer warns
	// when one isn't).
	std::vector<JointTransform> rest_pose;
	// The farthest vertex weighted on the joint, measured in the joint's bind space (0 for a joint no vertex follows):
	// the sphere a posed joint's vertices stay inside.
	std::vector<float> joint_radii;
};

// A model file's mesh on the CPU (ADR 0012), kept while the mesh Asset lives. One set of streams is shared by every part
// (MeshParts): position is always there; each other stream is either empty (no primitive has it) or one entry per
// position, a primitive lacking it filled with the default below. `indices` index the streams directly.
// - Static nodes' transforms are baked into their parts' positions, normals and tangents; nodes never become entities.
//   A skinned node's transform is ignored, as glTF specifies: its vertices stay in bind space.
// - normals: the file's, else the average of each vertex's triangle normals.
// - uv0 (TEXCOORD_0) defaults to (0, 0), colors (COLOR_0, RGBA 0..1, sRGB-encoded on import) to opaque white.
// - joints and weights (JOINTS_0, WEIGHTS_0) default to joint 0 at weight 0, a vertex no joint moves.
// - tangents (TANGENT, w the bitangent's sign) default to w = 0, meaning "derive it in the shader".
struct MeshAsset {
	std::vector<glm::vec3> positions;
	std::vector<glm::vec3> normals;
	std::vector<glm::vec2> uv0;
	std::vector<glm::vec4> colors;
	std::vector<glm::u16vec4> joints;
	std::vector<glm::vec4> weights;
	std::vector<glm::vec4> tangents;
	std::vector<uint32_t> indices;
	std::optional<MeshSkin> skin;
};

// Asset Role on a mesh Asset: `(PartMaterial, material)` for each material Asset its parts draw with, so the materials
// (and through them their images) live as long as the mesh. Not exclusive: a mesh has one pair per material.
struct PartMaterial {};

// Which joint property an animation channel drives.
enum class ChannelPath {
	Translation,
	Rotation,
	Scale,
};

// How a channel's value moves between keyframes, after glTF's sampler interpolation.
enum class Interpolation {
	Linear, // linear for translation and scale, spherical linear for rotation
	Step,   // holds each keyframe's value until the next
	CubicSpline,
};

// One animated property of one joint: keyframe `times` (seconds, increasing) and their `values`. Translation and scale
// use xyz; rotation is a quaternion in xyzw. A CubicSpline channel has three values per keyframe: in-tangent, value,
// out-tangent.
struct AnimationChannel {
	std::string joint; // the target node's name: a clip binds to any rig by joint name
	ChannelPath path{ChannelPath::Translation};
	Interpolation interpolation{Interpolation::Linear};
	std::vector<float> times;
	std::vector<glm::vec4> values;
};

// One clip of an animation set: its name, length in seconds (its last keyframe on any channel) and channels.
struct AnimationClip {
	std::string name;
	float duration{0.0F};
	std::vector<AnimationChannel> channels;
};

// An animation-set Asset's clips, in file order, read from the model file on the CPU. Empty when the file failed to load
// or holds no animations.
struct AnimationClips {
	std::vector<AnimationClip> clips;
};

// Central asset ownership singleton, set on the world by AssetsModule.
// - `root` is the entity every Asset is a child of, outside every scene.
// - `entities` maps "<type>:<path>" to that path's Asset entity.
struct AssetRegistry {
	flecs::entity_t root{0};
	std::unordered_map<std::string, flecs::entity_t> entities; // "<type>:<path>" -> Asset entity
};

} // namespace engine::assets
