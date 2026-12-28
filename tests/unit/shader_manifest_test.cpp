// gfx's shader manifest (shaders.json) and variants, on the CPU: what an entry declares, which flag combinations are
// valid for each pass kind, the WGSL const prelude a variant is compiled with, and the source it's composed into.
#include <gtest/gtest.h>

#include <string>

#include <nlohmann/json.hpp>

#include "engine/gfx/shaders/shaders.hpp"
#include "temp_directory.hpp"

using engine::gfx::ParseShaderManifest;
using engine::gfx::PassKind;
using engine::gfx::ShaderVariant;
using engine::gfx::ValidVariants;
using engine::gfx::VariantPrelude;

TEST(ShaderManifest, ListsEachShaderWithItsFlags) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({
		"shaders": [
			{ "path": "standard.wgsl" },
			{ "path": "grass.wgsl", "flags": ["WIND", "SWAY"] }
		]
	})"));

	ASSERT_TRUE(manifest) << manifest.error();
	ASSERT_EQ(manifest->shaders.size(), 2U);
	EXPECT_EQ(manifest->shaders[0].path, "standard.wgsl");
	EXPECT_TRUE(manifest->shaders[0].flags.empty());
	EXPECT_EQ(manifest->shaders[1].path, "grass.wgsl");
	EXPECT_EQ(manifest->shaders[1].flags, (std::vector<std::string>{"WIND", "SWAY"}));
}

TEST(ShaderManifest, RejectsAnEntryWithoutAPath) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({ "shaders": [ { "flags": [] } ] })"));

	ASSERT_FALSE(manifest);
	EXPECT_NE(manifest.error().find("path"), std::string::npos);
}

TEST(ShaderManifest, RejectsMoreThanFourOwnFlags) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({
		"shaders": [ { "path": "a.wgsl", "flags": ["A", "B", "C", "D", "E"] } ]
	})"));

	ASSERT_FALSE(manifest);
	EXPECT_NE(manifest.error().find("a.wgsl"), std::string::npos);
}

TEST(ShaderManifest, RejectsAFlagTheEngineOwns) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({
		"shaders": [ { "path": "a.wgsl", "flags": ["UNLIT"] } ]
	})"));

	ASSERT_FALSE(manifest);
	EXPECT_NE(manifest.error().find("UNLIT"), std::string::npos);
}

TEST(ShaderManifest, RejectsAFlagThatIsNoIdentifier) {
	for (const char* flag : {"", "2FAST", "HAS SPACE", "dash-ed"}) {
		nlohmann::json doc;
		doc["shaders"] = {{{"path", "a.wgsl"}, {"flags", {flag}}}};

		EXPECT_FALSE(ParseShaderManifest(doc)) << '"' << flag << '"';
	}
}

TEST(ShaderManifest, RejectsARepeatedFlag) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({
		"shaders": [ { "path": "a.wgsl", "flags": ["WIND", "WIND"] } ]
	})"));

	EXPECT_FALSE(manifest);
}

TEST(ShaderVariants, TheOpaqueAndTranslucentPassesTakeEveryMaskAndUnlitCombination) {
	const engine::gfx::ManifestEntry entry{.path = "standard.wgsl"};

	const auto variants = ValidVariants(entry);

	EXPECT_EQ(variants.size(), 8U);
	for (const PassKind pass : {PassKind::Opaque, PassKind::Translucent}) {
		for (const bool mask : {false, true}) {
			for (const bool unlit : {false, true}) {
				const ShaderVariant wanted{.pass = pass, .alpha_mask = mask, .unlit = unlit};
				EXPECT_NE(std::ranges::find(variants, wanted), variants.end()) << mask << unlit;
			}
		}
	}
}

TEST(ShaderVariants, OwnFlagsMultiplyTheEngineCombinations) {
	const engine::gfx::ManifestEntry entry{.path = "grass.wgsl", .flags = {"WIND", "SWAY"}};

	const auto variants = ValidVariants(entry);

	EXPECT_EQ(variants.size(), 32U); // 4 own-flag combinations x 8 engine ones
	EXPECT_EQ(std::ranges::count(variants, 0b11U, &ShaderVariant::own_flags), 8);
}

TEST(ShaderVariants, ThePreludeDeclaresEveryFlagAsAConst) {
	const engine::gfx::ManifestEntry entry{.path = "grass.wgsl", .flags = {"WIND", "SWAY"}};
	const ShaderVariant variant{.pass = PassKind::Opaque, .alpha_mask = true, .unlit = false, .own_flags = 0b10U};

	EXPECT_EQ(
		VariantPrelude(entry, variant),
		"const ALPHA_MASK = true;\n"
		"const UNLIT = false;\n"
		"const WIND = false;\n"
		"const SWAY = true;\n"
	);
}

namespace {

// The default vertex_offset ComposeSurfaceSource adds when a shader declares none.
constexpr auto kDefaultVertexOffset = "fn vertex_offset(in: VertexIn) -> vec3f {\n\treturn vec3f(0.0);\n}\n";

// A surface shader's composed source, over stub engine files, for `shader_text`.
std::string ComposedText(const std::string& name, const std::string& shader_text) {
	const test_support::TempDirectory dir(name);
	for (const char* file : {"bindings.wgsl", "surface.wgsl", "material.wgsl", "opaque.wgsl"}) {
		dir.Write(file, "// stub\n");
	}
	dir.Write("mine.wgsl", shader_text);
	const auto source =
		engine::gfx::ComposeSurfaceSource(dir.Path(), dir.Path(), engine::gfx::ManifestEntry{.path = "mine.wgsl"}, {});
	EXPECT_TRUE(source.has_value());
	return source ? source->Text() : std::string{};
}

} // namespace

TEST(SurfaceSource, AShaderWithoutVertexOffsetGetsTheDefault) {
	const std::string text = ComposedText("compose_no_offset", "fn surface(in: SurfaceIn) -> SurfaceOut { }\n");
	EXPECT_NE(text.find(kDefaultVertexOffset), std::string::npos);
}

TEST(SurfaceSource, AShaderDeclaringVertexOffsetKeepsItsOwn) {
	const std::string text =
		ComposedText("compose_own_offset", "fn vertex_offset(in: VertexIn) -> vec3f {\n\treturn vec3f(1.0);\n}\n");
	EXPECT_EQ(text.find(kDefaultVertexOffset), std::string::npos);
}

TEST(SurfaceSource, AVertexOffsetNamedOnlyInACommentStillGetsTheDefault) {
	const std::string text = ComposedText(
		"compose_comment_offset",
		"// fn vertex_offset(in: VertexIn) would bend it\n/* fn vertex_offset( */\nfn surface(in: SurfaceIn) -> "
		"SurfaceOut { }\n"
	);
	EXPECT_NE(text.find(kDefaultVertexOffset), std::string::npos);
}
