#include "surface_source.hpp"

namespace engine::gfx {

namespace {

constexpr auto kNoVertexOffset = "fn vertex_offset(in: VertexIn) -> vec3f {\n\treturn vec3f(0.0);\n}\n";

const char* PassFile(const PassKind pass) {
	switch (pass) {
	case PassKind::Opaque: return "opaque.wgsl";
	}
	return "opaque.wgsl";
}

} // namespace

std::expected<ShaderSource, std::string> ComposeSurfaceSource(
	const std::filesystem::path& engine_dir,
	const std::filesystem::path& shader_dir,
	const ManifestEntry& entry,
	const ShaderVariant& variant
) {
	ShaderSource source;
	source.AppendText(VariantPrelude(entry, variant), "<variant flags>");
	for (const char* file : {"bindings.wgsl", "surface.wgsl", "material.wgsl"}) {
		if (auto appended = source.AppendFile(engine_dir / file); !appended) {
			return std::unexpected(std::move(appended).error());
		}
	}
	const std::size_t shader_start = source.Text().size();
	if (auto appended = source.AppendFile(shader_dir / entry.path); !appended) {
		return std::unexpected(std::move(appended).error());
	}
	if (source.Text().find("fn vertex_offset(", shader_start) == std::string::npos) {
		source.AppendText(kNoVertexOffset, "<no vertex_offset>");
	}
	if (auto appended = source.AppendFile(engine_dir / PassFile(variant.pass)); !appended) {
		return std::unexpected(std::move(appended).error());
	}
	return source;
}

} // namespace engine::gfx
