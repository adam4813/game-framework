// gfx's shader manifest (shaders.json) and variants, on the CPU: what an entry declares, which flag combinations are
// valid for each pass kind, the WGSL const prelude a variant is compiled with, and the source it's composed into.
#include <gtest/gtest.h>

#include <string>

#include <nlohmann/json.hpp>

#include "engine/gfx/shaders/shaders.hpp"
#include "temp_directory.hpp"

using engine::gfx::MaterialDeclarations;
using engine::gfx::ParamType;
using engine::gfx::ParseShaderManifest;
using engine::gfx::PassKind;
using engine::gfx::ReadParamValue;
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

TEST(ShaderManifest, AnEntryDeclaresItsOwnTexturesAndParams) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({
		"shaders": [ {
			"path": "grass.wgsl",
			"textures": ["noise"],
			"params": {
				"wind": { "type": "f32", "default": 0.3 },
				"tint": { "type": "color", "default": [255, 0, 51, 255] },
				"sway": { "type": "vec2", "default": [1.0, 2.0] }
			}
		} ]
	})"));

	ASSERT_TRUE(manifest) << manifest.error();
	const auto& entry = manifest->shaders[0];
	EXPECT_TRUE(entry.pbr_maps);
	EXPECT_EQ(entry.textures, (std::vector<std::string>{"noise"}));
	ASSERT_EQ(entry.params.size(), 3U);
	const auto* wind = entry.FindParam("wind");
	const auto* tint = entry.FindParam("tint");
	const auto* sway = entry.FindParam("sway");
	ASSERT_NE(wind, nullptr);
	ASSERT_NE(tint, nullptr);
	ASSERT_NE(sway, nullptr);
	EXPECT_EQ(wind->type, ParamType::F32);
	EXPECT_FLOAT_EQ(wind->value.x, 0.3F);
	EXPECT_EQ(tint->type, ParamType::Color);
	EXPECT_EQ(tint->value, glm::vec4(1.0F, 0.0F, 0.2F, 1.0F)); // 0..255 as the engine's colors, read as 0..1
	EXPECT_EQ(sway->value, glm::vec4(1.0F, 2.0F, 0.0F, 0.0F));
	EXPECT_EQ(entry.FindParam("nope"), nullptr);
}

// The material block starts with the engine's 48 bytes (color, emissive, alpha_cutoff, metallic, roughness, normal_scale,
// occlusion_strength); the params follow in name order, each at WGSL's uniform alignment: f32 4, vec2 8, vec3/vec4/color 16.
TEST(ShaderManifest, ParamsLandAtTheirWgslOffsetsAfterTheEngineFields) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({
		"shaders": [ {
			"path": "a.wgsl",
			"params": {
				"a": { "type": "f32" },
				"b": { "type": "vec2" },
				"c": { "type": "vec3" },
				"d": { "type": "f32" },
				"e": { "type": "vec4" }
			}
		} ]
	})"));

	ASSERT_TRUE(manifest) << manifest.error();
	const auto& entry = manifest->shaders[0];
	EXPECT_EQ(entry.FindParam("a")->offset, 48U);
	EXPECT_EQ(entry.FindParam("b")->offset, 56U);
	EXPECT_EQ(entry.FindParam("c")->offset, 64U);
	EXPECT_EQ(entry.FindParam("d")->offset, 76U); // in vec3's last 4 bytes, as WGSL packs it
	EXPECT_EQ(entry.FindParam("e")->offset, 80U);
}

TEST(ShaderManifest, PbrMapsOffFreesAllSevenTextureBindings) {
	nlohmann::json doc;
	doc["shaders"] = {{{"path", "a.wgsl"}, {"pbr_maps", false}, {"textures", {"a", "b", "c", "d", "e", "f", "g"}}}};

	const auto manifest = ParseShaderManifest(doc);

	ASSERT_TRUE(manifest) << manifest.error();
	EXPECT_FALSE(manifest->shaders[0].pbr_maps);
	EXPECT_EQ(manifest->shaders[0].textures.size(), 7U);
}

TEST(ShaderManifest, RejectsMoreTexturesThanTheMaterialGroupHolds) {
	nlohmann::json with_maps;
	with_maps["shaders"] = {{{"path", "a.wgsl"}, {"textures", {"a", "b", "c", "d"}}}};
	nlohmann::json without_maps;
	without_maps["shaders"] = {
		{{"path", "a.wgsl"}, {"pbr_maps", false}, {"textures", {"a", "b", "c", "d", "e", "f", "g", "h"}}}
	};

	EXPECT_FALSE(ParseShaderManifest(with_maps)) << "3 beside the 4 PBR maps";
	EXPECT_FALSE(ParseShaderManifest(without_maps)) << "7 without them";
}

TEST(ShaderManifest, RejectsATextureOrParamNamedLikeTheEngines) {
	for (const char* entry : {
			 R"({ "path": "a.wgsl", "textures": ["albedo"] })",
			 R"({ "path": "a.wgsl", "textures": ["noise", "noise"] })",
			 R"({ "path": "a.wgsl", "textures": ["no ise"] })",
			 R"({ "path": "a.wgsl", "params": { "color": { "type": "f32" } } })",
			 R"({ "path": "a.wgsl", "params": { "alpha_cutoff": { "type": "f32" } } })",
			 R"({ "path": "a.wgsl", "params": { "roughness": { "type": "f32" } } })",
			 R"({ "path": "a.wgsl", "params": { "bad name": { "type": "f32" } } })",
		 }) {
		nlohmann::json doc;
		doc["shaders"] = {nlohmann::json::parse(entry)};

		EXPECT_FALSE(ParseShaderManifest(doc)) << entry;
	}
}

TEST(ShaderManifest, RejectsAParamWithAnUnknownTypeOrAMisshapenDefault) {
	for (const char* params : {
			 R"({ "wind": { "type": "f64" } })",
			 R"({ "wind": {} })",
			 R"({ "wind": { "type": "vec3", "default": [1, 2] } })",
			 R"({ "wind": { "type": "f32", "default": "strong" } })",
		 }) {
		nlohmann::json doc;
		doc["shaders"] = {{{"path", "a.wgsl"}, {"params", nlohmann::json::parse(params)}}};

		const auto manifest = ParseShaderManifest(doc);
		ASSERT_FALSE(manifest) << params;
		EXPECT_NE(manifest.error().find("wind"), std::string::npos) << manifest.error();
	}
}

TEST(ShaderManifest, RejectsParamsThatOverflowTheMaterialBlock) {
	nlohmann::json params;
	for (int i = 0; i < 14; ++i) {
		params["p" + std::to_string(i)] = {{"type", "vec4"}}; // 48 + 14 * 16 = 272 bytes, past 256
	}
	nlohmann::json doc;
	doc["shaders"] = {{{"path", "a.wgsl"}, {"params", params}}};

	EXPECT_FALSE(ParseShaderManifest(doc));
}

TEST(ShaderManifest, AParamValueIsReadByItsType) {
	const engine::gfx::ManifestParam wind{.name = "wind", .type = ParamType::F32};
	const engine::gfx::ManifestParam tint{.name = "tint", .type = ParamType::Color};

	EXPECT_EQ(ReadParamValue(wind, nlohmann::json(0.5)), glm::vec4(0.5F, 0.0F, 0.0F, 0.0F));
	EXPECT_EQ(ReadParamValue(tint, nlohmann::json::parse("[0, 255, 0, 255]")), glm::vec4(0.0F, 1.0F, 0.0F, 1.0F));
	EXPECT_FALSE(ReadParamValue(wind, nlohmann::json::parse("[0.5]")));
	EXPECT_FALSE(ReadParamValue(tint, nlohmann::json(1.0)));
}

// The group 2 the engine generates from an entry: the Material block (engine fields, then the params), the 4 PBR maps
// unless pbr_maps is off, then the entry's own textures, each a texture and its sampler.
TEST(MaterialDeclarations, DeclareTheBlockThePbrMapsAndTheOwnTextures) {
	const auto manifest = ParseShaderManifest(nlohmann::json::parse(R"({
		"shaders": [ {
			"path": "grass.wgsl",
			"textures": ["noise"],
			"params": { "wind": { "type": "f32" }, "tint": { "type": "color" } }
		} ]
	})"));
	ASSERT_TRUE(manifest) << manifest.error();

	const std::string wgsl = MaterialDeclarations(manifest->shaders[0]);

	EXPECT_NE(wgsl.find("\ttint: vec4f,\n\twind: f32,\n"), std::string::npos) << wgsl;
	EXPECT_NE(
		wgsl.find("@group(2) @binding(0) var<storage, read> material_slots: array<MaterialSlot>;"),
		std::string::npos
	);
	EXPECT_NE(wgsl.find("@group(2) @binding(1) var tex_albedo: texture_2d<f32>;"), std::string::npos);
	EXPECT_NE(wgsl.find("@group(2) @binding(8) var samp_emissive: sampler;"), std::string::npos);
	EXPECT_NE(wgsl.find("@group(2) @binding(9) var tex_noise: texture_2d<f32>;"), std::string::npos);
	EXPECT_NE(wgsl.find("@group(2) @binding(10) var samp_noise: sampler;"), std::string::npos);
}

TEST(MaterialDeclarations, WithoutPbrMapsTheOwnTexturesTakeTheFirstBindings) {
	const engine::gfx::ManifestEntry entry{.path = "a.wgsl", .textures = {"noise"}, .pbr_maps = false};

	const std::string wgsl = MaterialDeclarations(entry);

	EXPECT_EQ(wgsl.find("tex_albedo"), std::string::npos);
	EXPECT_NE(wgsl.find("@group(2) @binding(1) var tex_noise: texture_2d<f32>;"), std::string::npos);
	EXPECT_NE(wgsl.find("@group(2) @binding(2) var samp_noise: sampler;"), std::string::npos);
}

TEST(ShaderVariants, EveryPassTakesTheFlagsThatChangeWhatItDraws) {
	const engine::gfx::ManifestEntry entry{.path = "standard.wgsl"};

	const auto variants = ValidVariants(entry);

	EXPECT_EQ(variants.size(), 10U);
	for (const PassKind pass : {PassKind::Opaque, PassKind::Translucent}) {
		for (const bool mask : {false, true}) {
			for (const bool unlit : {false, true}) {
				const ShaderVariant wanted{.pass = pass, .alpha_mask = mask, .unlit = unlit};
				EXPECT_NE(std::ranges::find(variants, wanted), variants.end()) << mask << unlit;
			}
		}
	}
	for (const bool mask : {false, true}) {
		const ShaderVariant wanted{.pass = PassKind::DepthOnly, .alpha_mask = mask};
		EXPECT_NE(std::ranges::find(variants, wanted), variants.end()) << mask;
	}
}

TEST(ShaderVariants, OwnFlagsMultiplyTheEngineCombinations) {
	const engine::gfx::ManifestEntry entry{.path = "grass.wgsl", .flags = {"WIND", "SWAY"}};

	const auto variants = ValidVariants(entry);

	EXPECT_EQ(variants.size(), 40U); // 4 own-flag combinations x 10 engine ones
	EXPECT_EQ(std::ranges::count(variants, 0b11U, &ShaderVariant::own_flags), 10);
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
