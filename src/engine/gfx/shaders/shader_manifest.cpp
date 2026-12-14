#include "shader_manifest.hpp"

#include <algorithm>
#include <array>
#include <string_view>

#include <nlohmann/json.hpp>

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
	return entry;
}

} // namespace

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

} // namespace engine::gfx
