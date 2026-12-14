#pragma once

#include <compare>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json_fwd.hpp>

// The shader manifest (shaders.json, beside the shader files: the engine's and each game's) and the variants of each
// surface shader it lists. CPU only. A variant is compiled from a generated prelude of WGSL `const` flags, then the
// files; WGSL `override` is only for numeric tuning. ADR 0013.
namespace engine::gfx {

// The passes a surface shader is compiled for. Each has its own pass file, the bind group layout of its kind, its blend
// and depth state, and the engine flag combinations valid in it. Translucent shades as opaque does, blended and without
// writing depth; ALPHA_MASK stays valid there, so a see-through cutout keeps its holes. Depth-only and shadow come
// with the passes that use them.
enum class PassKind : uint8_t { Opaque, Translucent };

// The most flags of its own one shader declares: 4 give 16 combinations, times the engine's.
inline constexpr std::size_t kMaxOwnFlags = 4;

// One surface shader the manifest lists: its file, relative to the manifest, and the flags of its own.
struct ManifestEntry {
	std::string path;
	std::vector<std::string> flags;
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

// How a surface pipeline rasterizes: cull back faces unless double-sided; a mirrored transform turns its faces
// clockwise, so its front faces wind clockwise.
struct SurfaceRaster {
	bool double_sided{false};
	bool mirrored{false};

	auto operator<=>(const SurfaceRaster&) const = default;
};

// What tells one surface pipeline from another: the pipeline cache's key. The pass kind stands for the blend and depth
// state, the raster for cull and winding. The vertex layout (the one rigid layout) and the target formats (RGBA16F
// color, depth32float) have one value each in this phase, so they aren't in it.
struct SurfacePipelineKey {
	uint64_t shader{0}; // the surface shader: 0 for the standard one, the only one until custom shaders come
	ShaderVariant variant{};
	SurfaceRaster raster{};
	uint32_t samples{1}; // the targets' MSAA sample count

	auto operator<=>(const SurfacePipelineKey&) const = default;
};

// Reads a manifest document: `{"shaders": [{"path": "x.wgsl", "flags": ["WIND"]}]}`. Fails, naming the entry, on an
// entry without a path, more than kMaxOwnFlags flags, or a flag that is no WGSL identifier, repeats, or is the
// engine's (ALPHA_MASK, UNLIT).
[[nodiscard]] std::expected<ShaderManifest, std::string> ParseShaderManifest(const nlohmann::json& doc);

// Reads the manifest file at `path` with the core JSON loader. Fails, naming the file, when it can't be read.
[[nodiscard]] std::expected<ShaderManifest, std::string> LoadShaderManifest(const std::filesystem::path& path);

// Every variant of `entry` that some pass draws: each pass kind's valid engine flags (opaque and translucent: every
// ALPHA_MASK and UNLIT combination) for each combination of the entry's own flags.
[[nodiscard]] std::vector<ShaderVariant> ValidVariants(const ManifestEntry& entry);

// The WGSL a variant's source starts with: a `const NAME = true|false;` line per engine flag, then per own flag.
[[nodiscard]] std::string VariantPrelude(const ManifestEntry& entry, const ShaderVariant& variant);

} // namespace engine::gfx
