#include "surface_source.hpp"

#include <string_view>

namespace engine::gfx {

namespace {

constexpr auto kNoVertexOffset = "fn vertex_offset(in: VertexIn) -> vec3f {\n\treturn vec3f(0.0);\n}\n";

// `text` with its WGSL comments (`// ...` to the line's end, `/* ... */`, which nest) blanked out.
std::string WithoutComments(const std::string_view text) {
	std::string code;
	code.reserve(text.size());
	int block_depth = 0;
	for (std::size_t i = 0; i < text.size(); ++i) {
		const std::string_view rest = text.substr(i);
		if (rest.starts_with("/*")) {
			++block_depth;
			++i;
		}
		else if (block_depth > 0 && rest.starts_with("*/")) {
			--block_depth;
			++i;
		}
		else if (block_depth == 0 && rest.starts_with("//")) {
			i = text.find('\n', i);
			if (i == std::string_view::npos) {
				break;
			}
			code += '\n';
		}
		else if (block_depth == 0) {
			code += text[i];
		}
	}
	return code;
}

bool HasVertexOffset(const std::string_view shader) {
	return WithoutComments(shader).find("fn vertex_offset(") != std::string::npos;
}

const char* PassFile(const PassKind pass) {
	switch (pass) {
	case PassKind::Opaque:
	case PassKind::Translucent: // blending and depth write are pipeline state
	case PassKind::DepthOnly:   // another fragment entry point (fs_depth_only), or none
		return "opaque.wgsl";
	}
	return "opaque.wgsl";
}

// Which of the engine's files go around the shader: all of them for a pass, only the contract for the purity check.
enum class Scope { InPass, Alone };

std::expected<ShaderSource, std::string> Compose(
	const std::filesystem::path& engine_dir,
	const std::filesystem::path& shader_dir,
	const ManifestEntry& entry,
	const ShaderVariant& variant,
	const Scope scope
) {
	ShaderSource source;
	source.AppendText(VariantPrelude(entry, variant), "<variant flags>");
	if (scope == Scope::InPass) {
		if (auto appended = source.AppendFile(engine_dir / "bindings.wgsl"); !appended) {
			return std::unexpected(std::move(appended).error());
		}
	}
	if (auto appended = source.AppendFile(engine_dir / "surface.wgsl"); !appended) {
		return std::unexpected(std::move(appended).error());
	}
	source.AppendText(MaterialDeclarations(entry), "<material group of " + entry.path + ">");
	// The standard material reads the PBR maps, so it's there only when they are.
	if (entry.pbr_maps) {
		if (auto appended = source.AppendFile(engine_dir / "material.wgsl"); !appended) {
			return std::unexpected(std::move(appended).error());
		}
	}
	const std::size_t shader_start = source.Text().size();
	if (auto appended = source.AppendFile(shader_dir / entry.path); !appended) {
		return std::unexpected(std::move(appended).error());
	}
	if (!HasVertexOffset(std::string_view{source.Text()}.substr(shader_start))) {
		source.AppendText(kNoVertexOffset, "<no vertex_offset>");
	}
	if (scope == Scope::InPass) {
		if (auto appended = source.AppendFile(engine_dir / PassFile(variant.pass)); !appended) {
			return std::unexpected(std::move(appended).error());
		}
	}
	return source;
}

} // namespace

std::expected<ShaderSource, std::string> ComposeSurfaceSource(
	const std::filesystem::path& engine_dir,
	const std::filesystem::path& shader_dir,
	const ManifestEntry& entry,
	const ShaderVariant& variant
) {
	return Compose(engine_dir, shader_dir, entry, variant, Scope::InPass);
}

bool DeclaresVertexOffset(const std::filesystem::path& file) {
	ShaderSource source;
	return !source.AppendFile(file) || HasVertexOffset(source.Text());
}

std::expected<ShaderSource, std::string> ComposeSurfaceAlone(
	const std::filesystem::path& engine_dir,
	const std::filesystem::path& shader_dir,
	const ManifestEntry& entry,
	const ShaderVariant& variant
) {
	return Compose(engine_dir, shader_dir, entry, variant, Scope::Alone);
}

} // namespace engine::gfx
