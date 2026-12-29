#pragma once

#include <compare>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <glm/vec4.hpp>
#include <nlohmann/json_fwd.hpp>

// The shader manifest (shaders.json, beside the shader files: the engine's and each game's) and the variants of each
// surface shader it lists. CPU only. A variant is compiled from a generated prelude of WGSL `const` flags, then the
// files; WGSL `override` is only for numeric tuning. ADR 0013.
namespace engine::gfx {

// The shader manifest, beside the files it lists: the engine's and each game's.
inline constexpr auto kManifestFile = "shaders.json";

// The passes a surface shader is compiled for. Each has its blend and depth state, and the engine flag combinations
// valid in it. Translucent shades as opaque does, blended and without writing depth; ALPHA_MASK stays valid there, so a
// see-through cutout keeps its holes. DepthOnly has no color target and lands on opaque's depths exactly: the same
// vertex stage, and with ALPHA_MASK the same discard; UNLIT makes no difference to it.
enum class PassKind : uint8_t { Opaque, Translucent, DepthOnly };

// The most flags of its own one shader declares: 4 give 16 combinations, times the engine's.
inline constexpr std::size_t kMaxOwnFlags = 4;

// The most textures of its own a shader adds to the material group: 3 beside the 4 PBR maps, 7 without them (group
// 1's 9 engine textures and these stay within WebGPU's core 16 sampled textures a stage).
inline constexpr std::size_t kMaxMaterialTextures = 7;
inline constexpr std::size_t kPbrMapCount = 4; // albedo, normal, orm, emissive, in binding order
// Bytes the material block may fill, and the stride of the material group's array of them, whatever the shader. The
// engine's color, emissive, alpha_cutoff, metallic, roughness, normal_scale and occlusion_strength take the first 48.
inline constexpr uint32_t kMaterialBlockBytes = 256;
inline constexpr uint32_t kMaterialEngineBytes = 48;

// A param's WGSL type. Color is a vec4f in 0..1, authored as the engine's colors are, sRGB-encoded [r, g, b, a] in
// 0..255; the shader reads it linear.
enum class ParamType : uint8_t { F32, Vec2, Vec3, Vec4, Color };

// One param of a shader's own, a member of its Material block that the file reads as `material.<name>`. `value` is
// the default (unused components 0); `offset` is its byte offset in the block, at WGSL's uniform alignment.
struct ManifestParam {
	std::string name;
	ParamType type{ParamType::F32};
	glm::vec4 value{0.0F};
	uint32_t offset{0};

	bool operator==(const ManifestParam&) const = default;
};

// One surface shader the manifest lists: its file, relative to the manifest, the flags of its own, and its own
// interface (ADR 0013): textures it reads as `tex_<name>` with `samp_<name>`, and params in name order. Without
// `pbr_maps` the 4 PBR maps (and standard_surface, which reads them) are left out of its material group.
struct ManifestEntry {
	std::string path;
	std::vector<std::string> flags;
	std::vector<std::string> textures;
	std::vector<ManifestParam> params;
	bool pbr_maps{true};

	bool operator==(const ManifestEntry&) const = default;

	// The param named `name`, or null.
	[[nodiscard]] const ManifestParam* FindParam(std::string_view name) const;
	// The textures its material group binds, the PBR maps included.
	[[nodiscard]] std::size_t MaterialTextureCount() const { return (pbr_maps ? kPbrMapCount : 0) + textures.size(); }
};

struct ShaderManifest {
	std::vector<ManifestEntry> shaders;
};

// One compiled form of a surface shader: the pass kind, the engine flags ALPHA_MASK (texels under the material's
// cutoff are dropped) and UNLIT (no scene lighting), and bit i of `own_flags` for the entry's flags[i].
struct ShaderVariant {
	PassKind pass{PassKind::Opaque};
	bool alpha_mask{false};
	bool unlit{false};
	uint32_t own_flags{0};

	auto operator<=>(const ShaderVariant&) const = default;
};

// Reads a manifest document:
//
//   {"shaders": [{"path": "grass.wgsl", "flags": ["WIND"], "textures": ["noise"],
//                 "params": {"wind": {"type": "f32", "default": 0.3}}, "pbr_maps": true}]}
//
// Fails, naming the entry, on an entry without a path; more than kMaxOwnFlags flags, or a flag that is no WGSL
// identifier, repeats, or is the engine's (ALPHA_MASK, UNLIT); more textures than the material group holds, or one
// that is no identifier, repeats or is a PBR map's name; a param whose name is no identifier or the engine's (color,
// emissive, alpha_cutoff, metallic, roughness, normal_scale, occlusion_strength), whose type is unknown or whose default
// doesn't fit it; or params past kMaterialBlockBytes.
[[nodiscard]] std::expected<ShaderManifest, std::string> ParseShaderManifest(const nlohmann::json& doc);

// `json` as a value of `param`'s type: a number for f32, a list of 2 to 4 numbers for the vectors, 4 numbers in
// 0..255 for a color. None when it doesn't fit. What the manifest's defaults and level JSON's params are read with.
// The bytes a param of `type` fills in the material block: its components, 4 bytes each.
[[nodiscard]] uint32_t ParamSize(ParamType type);

[[nodiscard]] std::optional<glm::vec4> ReadParamValue(const ManifestParam& param, const nlohmann::json& json);

// Reads the manifest file at `path` with the core JSON loader. Fails, naming the file, when it can't be read.
[[nodiscard]] std::expected<ShaderManifest, std::string> LoadShaderManifest(const std::filesystem::path& path);

// Every variant of `entry` that some pass draws: each pass kind's valid engine flags (opaque and translucent: every
// ALPHA_MASK and UNLIT combination; depth-only: ALPHA_MASK alone) for each combination of the entry's own flags.
[[nodiscard]] std::vector<ShaderVariant> ValidVariants(const ManifestEntry& entry);

// The WGSL a variant's source starts with: a `const NAME = true|false;` line per engine flag, then per own flag.
[[nodiscard]] std::string VariantPrelude(const ManifestEntry& entry, const ShaderVariant& variant);

// The material group (group 2) the engine generates for `entry`, so its file names no @group or @binding: the
// Material blocks (the engine's fields, then the params) at binding 0, which load_material(slot) copies into the
// `material` a surface shader reads, then a texture and its sampler per texture at
// bindings 1 and 2, 3 and 4, ...: the PBR maps first (tex_albedo, tex_normal, tex_orm, tex_emissive) unless pbr_maps
// is off, then the entry's own (tex_<name>, samp_<name>). gfx's MakeMaterialLayout builds the same layout.
[[nodiscard]] std::string MaterialDeclarations(const ManifestEntry& entry);

} // namespace engine::gfx
