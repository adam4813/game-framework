#include "shader_manifest.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <string_view>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/core/core_types.hpp"
#include "engine/core/json_util.hpp"

namespace engine::gfx {

namespace {

// The engine's own flags, as WGSL consts: a shader's flags can't take these names.
constexpr std::string_view kAlphaMaskFlag = "ALPHA_MASK";
constexpr std::string_view kUnlitFlag = "UNLIT";
constexpr std::array kEngineFlags{kAlphaMaskFlag, kUnlitFlag};

// A WGSL identifier as a flag needs one: a letter or underscore, then letters, digits and underscores.
bool IsIdentifier(const std::string_view name) {
	const auto letter = [](const char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
	const auto digit = [](const char c) { return c >= '0' && c <= '9'; };
	return !name.empty()
		   && letter(name.front())
		   && std::ranges::all_of(name, [&](const char c) { return letter(c) || digit(c); });
}

// The PBR maps' names, in binding order: a shader's own textures can't take them.
constexpr std::array<std::string_view, kPbrMapCount> kPbrMaps{"albedo", "normal", "orm", "emissive"};
// The engine's Material members: a shader's params can't take these names.
constexpr std::array<std::string_view, 7> kEngineParams{
	"color",
	"emissive",
	"alpha_cutoff",
	"metallic",
	"roughness",
	"normal_scale",
	"occlusion_strength"
};

struct ParamTypeInfo {
	std::string_view name;
	std::string_view wgsl;
	uint32_t size;  // bytes
	uint32_t align; // WGSL's uniform alignment
	int components;
};

constexpr std::array kParamTypes{
	ParamTypeInfo{.name = "f32", .wgsl = "f32", .size = 4, .align = 4, .components = 1},
	ParamTypeInfo{.name = "vec2", .wgsl = "vec2f", .size = 8, .align = 8, .components = 2},
	ParamTypeInfo{.name = "vec3", .wgsl = "vec3f", .size = 12, .align = 16, .components = 3},
	ParamTypeInfo{.name = "vec4", .wgsl = "vec4f", .size = 16, .align = 16, .components = 4},
	ParamTypeInfo{.name = "color", .wgsl = "vec4f", .size = 16, .align = 16, .components = 4},
};

static_assert(kParamTypes.size() == static_cast<std::size_t>(ParamType::Color) + 1, "one row per ParamType");

// kParamTypes is in ParamType's order.
const ParamTypeInfo& InfoOf(const ParamType type) { return kParamTypes[static_cast<std::size_t>(type)]; }

std::expected<void, std::string> ParseTextures(const nlohmann::json& doc, ManifestEntry& entry) {
	if (!doc.contains("textures")) return {};
	if (!doc["textures"].is_array()) return std::unexpected(entry.path + ": \"textures\" is not a list");
	for (const auto& texture : doc["textures"]) {
		if (!texture.is_string() || !IsIdentifier(texture.get<std::string>())) {
			return std::unexpected(entry.path + ": texture " + texture.dump() + " is not a WGSL identifier");
		}
		std::string name = texture.get<std::string>();
		if (std::ranges::find(kPbrMaps, name) != kPbrMaps.end()) {
			return std::unexpected(entry.path + ": texture " + name + " is a PBR map's name");
		}
		if (std::ranges::find(entry.textures, name) != entry.textures.end()) {
			return std::unexpected(entry.path + ": texture " + name + " is listed twice");
		}
		entry.textures.push_back(std::move(name));
	}
	if (entry.MaterialTextureCount() > kMaxMaterialTextures) {
		return std::unexpected(
			entry.path
			+ ": "
			+ std::to_string(entry.textures.size())
			+ " textures, more than the material group's "
			+ std::to_string(kMaxMaterialTextures - (entry.pbr_maps ? kPbrMapCount : 0))
			+ (entry.pbr_maps ? " beside the PBR maps" : "")
		);
	}
	return {};
}

// Reads the params (a JSON object, so in name order) and lays them out after the engine's fields.
std::expected<void, std::string> ParseParams(const nlohmann::json& doc, ManifestEntry& entry) {
	if (!doc.contains("params")) return {};
	if (!doc["params"].is_object()) return std::unexpected(entry.path + ": \"params\" is not an object");
	uint32_t offset = kMaterialEngineBytes;
	for (const auto& [name, spec] : doc["params"].items()) {
		const std::string where = entry.path + ": param " + name;
		if (!IsIdentifier(name)) return std::unexpected(where + " is not a WGSL identifier");
		if (std::ranges::find(kEngineParams, name) != kEngineParams.end()) {
			return std::unexpected(where + " is the engine's");
		}
		const std::string type_name = spec.is_object() ? spec.value("type", std::string{}) : std::string{};
		const auto type = std::ranges::find(kParamTypes, type_name, &ParamTypeInfo::name);
		if (type == kParamTypes.end()) {
			return std::unexpected(where + " has no type f32, vec2, vec3, vec4 or color");
		}
		ManifestParam param{
			.name = name,
			.type = static_cast<ParamType>(std::distance(kParamTypes.begin(), type)),
		};
		if (spec.contains("default")) {
			const auto value = ReadParamValue(param, spec["default"]);
			if (!value) return std::unexpected(where + ": default " + spec["default"].dump() + " is no " + type_name);
			param.value = *value;
		}
		offset = (offset + type->align - 1) / type->align * type->align;
		param.offset = offset;
		offset += type->size;
		entry.params.push_back(std::move(param));
	}
	if (offset > kMaterialBlockBytes) {
		return std::unexpected(
			entry.path
			+ ": params fill "
			+ std::to_string(offset)
			+ " bytes, past "
			+ std::to_string(kMaterialBlockBytes)
		);
	}
	return {};
}

std::expected<ManifestEntry, std::string> ParseEntry(const nlohmann::json& doc, const std::size_t index) {
	if (!doc.is_object() || !doc.contains("path") || !doc["path"].is_string()) {
		return std::unexpected("shaders[" + std::to_string(index) + "] has no \"path\"");
	}
	ManifestEntry entry{.path = doc["path"].get<std::string>()};
	if (doc.contains("flags")) {
		if (!doc["flags"].is_array()) return std::unexpected(entry.path + ": \"flags\" is not a list");
		for (const auto& flag : doc["flags"]) {
			if (!flag.is_string() || !IsIdentifier(flag.get<std::string>())) {
				return std::unexpected(entry.path + ": flag " + flag.dump() + " is not a WGSL identifier");
			}
			std::string name = flag.get<std::string>();
			if (std::ranges::find(kEngineFlags, name) != kEngineFlags.end()) {
				return std::unexpected(entry.path + ": flag " + name + " is the engine's");
			}
			if (std::ranges::find(entry.flags, name) != entry.flags.end()) {
				return std::unexpected(entry.path + ": flag " + name + " is listed twice");
			}
			entry.flags.push_back(std::move(name));
		}
	}
	if (entry.flags.size() > kMaxOwnFlags) {
		return std::unexpected(
			entry.path + ": " + std::to_string(entry.flags.size()) + " flags, more than " + std::to_string(kMaxOwnFlags)
		);
	}
	entry.pbr_maps = doc.value("pbr_maps", true);
	if (auto textures = ParseTextures(doc, entry); !textures) return std::unexpected(std::move(textures).error());
	if (auto params = ParseParams(doc, entry); !params) return std::unexpected(std::move(params).error());
	return entry;
}

} // namespace

const ManifestParam* ManifestEntry::FindParam(const std::string_view name) const {
	const auto found = std::ranges::find(params, name, &ManifestParam::name);
	return found != params.end() ? &*found : nullptr;
}

uint32_t ParamSize(const ParamType type) { return InfoOf(type).size; }

std::optional<glm::vec4> ReadParamValue(const ManifestParam& param, const nlohmann::json& json) {
	const ParamTypeInfo& info = InfoOf(param.type);
	if (info.components == 1) {
		if (!json.is_number()) return std::nullopt;
		return glm::vec4(json.get<float>(), 0.0F, 0.0F, 0.0F);
	}
	if (!json.is_array() || std::cmp_not_equal(json.size(), info.components)) return std::nullopt;
	glm::vec4 value{0.0F};
	for (int i = 0; i < info.components; ++i) {
		const auto& number = json[static_cast<std::size_t>(i)];
		if (!number.is_number()) return std::nullopt;
		value[i] = number.get<float>();
	}
	return param.type == ParamType::Color ? value / core::kRgbaChannelMax : value;
}

std::expected<ShaderManifest, std::string> ParseShaderManifest(const nlohmann::json& doc) {
	if (!doc.is_object() || !doc.contains("shaders") || !doc["shaders"].is_array()) {
		return std::unexpected("no \"shaders\" list");
	}
	ShaderManifest manifest;
	for (std::size_t i = 0; i < doc["shaders"].size(); ++i) {
		auto entry = ParseEntry(doc["shaders"][i], i);
		if (!entry) return std::unexpected(std::move(entry).error());
		manifest.shaders.push_back(*std::move(entry));
	}
	return manifest;
}

std::expected<ShaderManifest, std::string> LoadShaderManifest(const std::filesystem::path& path) {
	const auto doc = core::LoadJsonFile(path.generic_string(), "gfx");
	if (!doc) return std::unexpected("cannot read shader manifest '" + path.generic_string() + "'");
	auto manifest = ParseShaderManifest(*doc);
	if (!manifest) return std::unexpected(path.generic_string() + ": " + manifest.error());
	return manifest;
}

std::vector<ShaderVariant> ValidVariants(const ManifestEntry& entry) {
	std::vector<ShaderVariant> variants;
	const uint32_t own_combinations = 1U << entry.flags.size();
	for (uint32_t own = 0; own < own_combinations; ++own) {
		for (const PassKind pass : {PassKind::Opaque, PassKind::Translucent}) {
			for (const bool mask : {false, true}) {
				for (const bool unlit : {false, true}) {
					variants.push_back({.pass = pass, .alpha_mask = mask, .unlit = unlit, .own_flags = own});
				}
			}
		}
		for (const bool mask : {false, true}) {
			variants.push_back({.pass = PassKind::DepthOnly, .alpha_mask = mask, .own_flags = own});
		}
	}
	return variants;
}

std::string VariantPrelude(const ManifestEntry& entry, const ShaderVariant& variant) {
	std::string prelude;
	const auto declare = [&prelude](const std::string_view name, const bool on) {
		prelude += "const ";
		prelude += name;
		prelude += on ? " = true;\n" : " = false;\n";
	};
	declare(kAlphaMaskFlag, variant.alpha_mask);
	declare(kUnlitFlag, variant.unlit);
	for (std::size_t i = 0; i < entry.flags.size(); ++i) {
		declare(entry.flags[i], (variant.own_flags & (1U << i)) != 0U);
	}
	return prelude;
}

std::string MaterialDeclarations(const ManifestEntry& entry) {
	std::string wgsl = "struct Material {\n"
					   "\tcolor: vec4f,      // the material color, 0..1\n"
					   "\temissive: vec3f,   // times emissive_strength\n"
					   "\talpha_cutoff: f32, // ALPHA_MASK drops a fragment whose SurfaceOut.coverage is below it\n"
					   "\tmetallic: f32,\n"
					   "\troughness: f32,\n"
					   "\tnormal_scale: f32,\n"
					   "\tocclusion_strength: f32,\n";
	for (const ManifestParam& param : entry.params) {
		wgsl += std::format("\t{}: {},\n", param.name, InfoOf(param.type).wgsl);
	}
	// The shader reads `material`, a copy the pass loads per vertex and per fragment, so draws of different materials
	// can share one instanced draw.
	wgsl += std::format(
		"}}\n"
		"struct MaterialSlot {{\n"
		"\t@size({}) block: Material,\n"
		"}}\n"
		"@group(2) @binding(0) var<storage, read> material_slots: array<MaterialSlot>;\n"
		"var<private> material: Material;\n"
		"fn load_material(slot: u32) {{\n"
		"\tmaterial = material_slots[slot].block;\n"
		"}}\n",
		kMaterialBlockBytes
	);
	uint32_t binding = 1;
	const auto declare = [&](const std::string_view name) {
		wgsl += std::format("@group(2) @binding({}) var tex_{}: texture_2d<f32>;\n", binding, name);
		wgsl += std::format("@group(2) @binding({}) var samp_{}: sampler;\n", binding + 1, name);
		binding += 2;
	};
	if (entry.pbr_maps) {
		std::ranges::for_each(kPbrMaps, declare);
	}
	std::ranges::for_each(entry.textures, declare);
	return wgsl;
}

} // namespace engine::gfx
