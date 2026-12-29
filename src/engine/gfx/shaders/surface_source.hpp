#pragma once

#include <expected>
#include <filesystem>
#include <string>

#include "shader_manifest.hpp"
#include "shader_source.hpp"

namespace engine::gfx {

// Where the engine's WGSL files are, under the root assets (copied into each game's): its bindings, the surface
// contract, the standard material, the pass files and the manifest.
inline constexpr auto kEngineShaderDir = "shaders/wgsl";
// The engine's default surface shader, which every material without its own draws with.
inline constexpr auto kStandardShaderFile = "standard.wgsl";
// The output step, which tone-maps the Frame's color target onto the window's surface.
inline constexpr auto kOutputShaderFile = "output.wgsl";
// The 3D lines step, which draws RenderFrame::lines in the scene's pass.
inline constexpr auto kLinesShaderFile = "lines.wgsl";
// The skinning pass, a compute shader that poses each skinned model's vertices once a Frame.
inline constexpr auto kSkinningShaderFile = "skinning.wgsl";
// The environment filter, which blurs the environment into the cube map surfaces reflect.
inline constexpr auto kEnvironmentShaderFile = "environment.wgsl";
// The bloom chain, which blurs the scene's light for the output step to mix in.
inline constexpr auto kBloomShaderFile = "bloom.wgsl";
// The sky step, which draws the environment behind the scene.
inline constexpr auto kSkyShaderFile = "sky.wgsl";
// The debug UI's picture of the shadow atlas.
inline constexpr auto kShadowAtlasViewShaderFile = "shadow_atlas_view.wgsl";
// What clears one tile of the shadow atlas.
inline constexpr auto kShadowClearShaderFile = "shadow_clear.wgsl";
// The 2D list, drawn onto the window's surface after the output step: shapes by signed distance and textured rects.
inline constexpr auto kCanvasShaderFile = "canvas.wgsl";

// The WGSL source of one variant of a surface shader, in order: the variant's flags (VariantPrelude), the engine's
// bindings and the surface contract from `engine_dir`, the entry's generated material group (MaterialDeclarations),
// the standard material (material.wgsl, only with the PBR maps it reads), then the shader's own file
// (`entry.path`, relative to `shader_dir`), a vertex_offset returning no offset when the shader declares none, and the
// pass kind's file. Every line keeps its file:line (ShaderSource::Locate). The error names a file that couldn't be read.
[[nodiscard]] std::expected<ShaderSource, std::string> ComposeSurfaceSource(
	const std::filesystem::path& engine_dir,
	const std::filesystem::path& shader_dir,
	const ManifestEntry& entry,
	const ShaderVariant& variant
);

// Whether the surface shader in `file` moves its vertices with a vertex_offset of its own. True when it can't be read.
[[nodiscard]] bool DeclaresVertexOffset(const std::filesystem::path& file);

// A surface shader with nothing else in scope, to check it's pure (ADR 0013): ComposeSurfaceSource's source without
// the engine's bindings or a pass, so a read of the camera, lights or the per-draw data fails to compile. Never drawn.
[[nodiscard]] std::expected<ShaderSource, std::string> ComposeSurfaceAlone(
	const std::filesystem::path& engine_dir,
	const std::filesystem::path& shader_dir,
	const ManifestEntry& entry,
	const ShaderVariant& variant
);

} // namespace engine::gfx
