#pragma once

#include <expected>
#include <filesystem>
#include <string>

#include "shader_manifest.hpp"
#include "shader_source.hpp"

namespace engine::gfx {

// The engine's WGSL files, under the root assets' shaders/wgsl/ (`engine_dir`), each composed into every surface
// shader's source.
inline constexpr auto kManifestFile = "shaders.json";

// The WGSL source of one variant of a surface shader, in order: the variant's flags (VariantPrelude), the engine's
// bindings, the surface contract and the standard material from `engine_dir`, then the shader's own file
// (`entry.path`, relative to `shader_dir`), a vertex_offset returning no offset when the shader declares none, and the
// pass kind's file. Every line keeps its file:line (ShaderSource::Locate). The error names a file that couldn't be read.
[[nodiscard]] std::expected<ShaderSource, std::string> ComposeSurfaceSource(
	const std::filesystem::path& engine_dir,
	const std::filesystem::path& shader_dir,
	const ManifestEntry& entry,
	const ShaderVariant& variant
);

} // namespace engine::gfx
