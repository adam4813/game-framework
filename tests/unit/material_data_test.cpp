// Material data (ADR 0013): alpha testing and the unlit look are Material fields, and a material's own look is a
// surface shader file held through the UseShader Asset Role, so level JSON never names an engine shader.

#include <algorithm>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>
#include <spdlog/pattern_formatter.h>
#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "scoped_default_logger.hpp"
#include "temp_directory.hpp"

using test_support::ScopedDefaultLogger;

using engine::assets::AssetPath;
using engine::assets::SurfaceInterface;
using engine::render::Material;
using engine::render::SurfaceInputs;
using engine::render::SurfaceParam;
using engine::render::UseShader;

namespace {

TEST(MaterialData, AnAlphaCutoffLoadsFromLevelJson) {
	const test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Leaves", "components": {"material": {"alpha_cutoff": 0.5}}},
		{"name": "Stone", "components": {"material": {}}}
	]})");

	EXPECT_FLOAT_EQ(w.World().lookup("Leaves").get<Material>().alpha_cutoff, 0.5F);
	EXPECT_FLOAT_EQ(w.World().lookup("Stone").get<Material>().alpha_cutoff, 0.0F); // 0: no alpha test
}

TEST(MaterialData, MetallicRoughnessAndEmissiveLoadFromLevelJson) {
	const test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Lamp", "components": {"material": {
			"metallic": 0.5, "roughness": 0.25, "normal_scale": 2.0, "occlusion_strength": 0.5, "emissive": [255, 120, 0, 255], "emissive_strength": 8.0}}},
		{"name": "Stone", "components": {"material": {}}}
	]})");

	const auto& lamp = w.World().lookup("Lamp").get<Material>();
	EXPECT_FLOAT_EQ(lamp.metallic, 0.5F);
	EXPECT_FLOAT_EQ(lamp.roughness, 0.25F);
	EXPECT_FLOAT_EQ(lamp.normal_scale, 2.0F);
	EXPECT_FLOAT_EQ(lamp.occlusion_strength, 0.5F);
	EXPECT_EQ(lamp.emissive.g, 120);
	EXPECT_FLOAT_EQ(lamp.emissive_strength, 8.0F);
	const auto& stone = w.World().lookup("Stone").get<Material>();
	EXPECT_FLOAT_EQ(stone.metallic, 0.0F);
	EXPECT_FLOAT_EQ(stone.roughness, 0.6F);
	EXPECT_FLOAT_EQ(stone.normal_scale, 1.0F);
	EXPECT_FLOAT_EQ(stone.occlusion_strength, 1.0F);
	EXPECT_EQ(stone.emissive.r + stone.emissive.g + stone.emissive.b, 0);
	EXPECT_FLOAT_EQ(stone.emissive_strength, 1.0F);
}

TEST(MaterialData, RetiredLightAndMaterialFieldsStillLoad) {
	// The planar shadows' and Phong's fields and "wireframe" are gone: a level that still has them loads without them.
	const test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Sun", "components": {"directional_light": {
			"intensity": 0.5, "shadow_ground_y": -2.0, "shadow_color": [8, 10, 14, 115],
			"specular_strength": 0.35, "shininess": 24.0, "shadow_distance": 25.0}}},
		{"name": "Crate", "components": {"material": {"wireframe": true, "unlit": true}}}
	]})");

	const auto& sun = w.World().lookup("Sun").get<engine::render::DirectionalLight>();
	EXPECT_FLOAT_EQ(sun.intensity, 0.5F);
	EXPECT_FLOAT_EQ(sun.shadow_distance, 25.0F);
	EXPECT_TRUE(w.World().lookup("Crate").get<Material>().unlit);
}

TEST(MaterialData, ASurfaceShaderIsOneSharedAssetNamedByItsPath) {
	const test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Pond", "components": {"material": {}, "shader": {"path": "shaders/water.wgsl"}}},
		{"name": "Lake", "components": {"material": {}, "shader": {"path": "shaders/water.wgsl"}}}
	]})");
	const flecs::entity shader = w.World().lookup("Pond").target<UseShader>();

	ASSERT_TRUE(shader.is_valid());
	EXPECT_EQ(w.World().lookup("Lake").target<UseShader>(), shader);
	EXPECT_EQ(shader.get<AssetPath>().path, engine::assets::ResolveAsset(w.World(), "shaders/water.wgsl"));
}

// A game's surface shader with its own shaders.json, under a scratch asset root.
constexpr auto kGrassManifest = R"({ "shaders": [ {
	"path": "grass.wgsl",
	"flags": ["WIND", "SWAY"],
	"textures": ["noise"],
	"params": { "wind": { "type": "f32", "default": 0.3 }, "tint": { "type": "color" } }
} ] })";

class ShaderAssets {
public:
	explicit ShaderAssets(const std::string& name) : dir_(name) {
		dir_.Write("shaders/grass/shaders.json", kGrassManifest);
		dir_.Write(
			"shaders/grass/grass.wgsl",
			"fn surface(in: SurfaceIn) -> SurfaceOut { return standard_surface(in); }\n"
		);
	}
	[[nodiscard]] std::string Root() const { return dir_.Path().generic_string(); }
	void Write(const std::string& relative, const std::string& text) const { dir_.Write(relative, text); }

private:
	test_support::TempDirectory dir_;
};

std::vector<std::string> LinesWith(const std::string& text, const std::string& needle) {
	std::vector<std::string> lines;
	std::istringstream in(text);
	for (std::string line; std::getline(in, line);) {
		if (line.find(needle) != std::string::npos) {
			lines.push_back(line);
		}
	}
	return lines;
}

TEST(MaterialData, AShaderObjectSetsTheMaterialsFlagsTexturesAndParams) {
	const ShaderAssets assets("material_shader_inputs");
	const test_support::EngineWorld w(assets.Root());
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Meadow", "components": {"material": {}, "shader": {
			"path": "shaders/grass/grass.wgsl",
			"flags": ["WIND"],
			"textures": {"noise": "textures/n.png"},
			"params": {"wind": 0.5, "tint": [255, 0, 0, 255]}
		}}}
	]})");
	const flecs::entity meadow = w.World().lookup("Meadow");

	ASSERT_TRUE(meadow.has<SurfaceInputs>());
	const auto& inputs = meadow.get<SurfaceInputs>();
	EXPECT_EQ(inputs.flags, (std::vector<std::string>{"WIND"}));
	ASSERT_EQ(inputs.params.size(), 2U);
	const auto wind = std::ranges::find(inputs.params, "wind", &SurfaceParam::name);
	const auto tint = std::ranges::find(inputs.params, "tint", &SurfaceParam::name);
	ASSERT_NE(wind, inputs.params.end());
	ASSERT_NE(tint, inputs.params.end());
	EXPECT_FLOAT_EQ(wind->value.x, 0.5F);
	EXPECT_EQ(tint->value, glm::vec4(1.0F, 0.0F, 0.0F, 1.0F));

	const flecs::entity noise_role = engine::assets::SurfaceTextureRole(w.World(), "noise");
	EXPECT_STREQ(noise_role.path().c_str(), "::SurfaceRole::noise");
	const flecs::entity noise = meadow.target(noise_role);
	ASSERT_TRUE(noise.is_valid());
	EXPECT_EQ(noise.get<AssetPath>().path, engine::assets::ResolveAsset(w.World(), "textures/n.png"));
}

TEST(MaterialData, AShadersOwnTextureIsAnExclusiveAssetRoleCountedAsAUser) {
	const ShaderAssets assets("material_shader_role");
	const test_support::EngineWorld w(assets.Root());
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Meadow", "components": {"material": {}, "shader": {
			"path": "shaders/grass/grass.wgsl", "textures": {"noise": "textures/a.png"}
		}}}
	]})");
	const flecs::entity meadow = w.World().lookup("Meadow");
	const flecs::entity role = engine::assets::SurfaceTextureRole(w.World(), "noise");
	const flecs::entity first = meadow.target(role);
	ASSERT_TRUE(first.is_valid());
	EXPECT_EQ(first.get<engine::assets::AssetUsers>().count, 1);

	meadow.add(role, engine::assets::LoadTexture(w.World(), engine::assets::ResolveAsset(w.World(), "textures/b.png")));

	EXPECT_EQ(meadow.target(role, 1), flecs::entity{}) << "exclusive: the new texture replaces the old";
	EXPECT_EQ(first.get<engine::assets::AssetUsers>().count, 0);
}

TEST(MaterialData, AnUnknownFlagTextureOrParamLogsOneLineNamingTheMaterialAndIsIgnored) {
	const ShaderAssets assets("material_shader_typos");
	const ScopedDefaultLogger log; // before the world, whose logger copies its sinks
	const test_support::EngineWorld w(assets.Root());
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Meadow", "components": {"material": {}, "shader": {
			"path": "shaders/grass/grass.wgsl",
			"flags": ["WINDY", "WIND"],
			"textures": {"nosie": "textures/n.png"},
			"params": {"wnid": 0.5, "wind": [1, 2]}
		}}}
	]})");
	const flecs::entity meadow = w.World().lookup("Meadow");

	const std::string out = log.Output();
	for (const char* key : {"WINDY", "nosie", "wnid", "wind"}) {
		const auto lines = LinesWith(out, std::string{"'"} + key + "'");
		ASSERT_EQ(lines.size(), 1U) << key << "\n" << out;
		EXPECT_NE(lines[0].find("Meadow"), std::string::npos) << lines[0];
	}
	EXPECT_EQ(meadow.get<SurfaceInputs>().flags, (std::vector<std::string>{"WIND"}));
	EXPECT_TRUE(meadow.get<SurfaceInputs>().params.empty()) << "wind's [1, 2] is no f32";
	EXPECT_FALSE(meadow.target(engine::assets::SurfaceTextureRole(w.World(), "nosie")).is_valid());
}

TEST(MaterialData, TheShaderAssetCarriesItsManifestEntry) {
	const ShaderAssets assets("material_shader_interface");
	const test_support::EngineWorld w(assets.Root());
	const flecs::entity shader = engine::assets::LoadSurfaceShader(
		w.World(),
		engine::assets::ResolveAsset(w.World(), "shaders/grass/grass.wgsl")
	);

	ASSERT_TRUE(shader.has<SurfaceInterface>());
	const auto& surface = shader.get<SurfaceInterface>();
	EXPECT_EQ(surface.entry.flags, (std::vector<std::string>{"WIND", "SWAY"}));
	ASSERT_EQ(surface.roles.size(), 1U);
	EXPECT_EQ(surface.roles[0], engine::assets::SurfaceTextureRole(w.World(), "noise").id());
}

TEST(MaterialData, AShaderWithNoManifestEntryHasNoInterfaceAndSaysSo) {
	const ShaderAssets assets("material_shader_unlisted");
	const ScopedDefaultLogger log; // before the world, whose logger copies its sinks
	const test_support::EngineWorld w(assets.Root());

	const flecs::entity shader = engine::assets::LoadSurfaceShader(
		w.World(),
		engine::assets::ResolveAsset(w.World(), "shaders/grass/unlisted.wgsl")
	);

	EXPECT_FALSE(shader.has<SurfaceInterface>());
	EXPECT_NE(log.Output().find("unlisted.wgsl"), std::string::npos) << log.Output();
}

// A role is registered with observers, which a stage can't make (a script's PostTick runs on one): a shader first
// loaded there whose texture role is new gets no interface and says why, and a level load later reads it.
TEST(MaterialData, AShaderFirstLoadedOnAStageWithANewTextureRoleWaitsForTheRealWorld) {
	const ShaderAssets assets("material_shader_stage");
	const ScopedDefaultLogger log; // before the world, whose logger copies its sinks
	const test_support::EngineWorld w(assets.Root());
	const std::string path = engine::assets::ResolveAsset(w.World(), "shaders/grass/grass.wgsl");

	w.World().readonly_begin();
	const flecs::world stage = w.World().get_stage(0);
	const flecs::entity queued = engine::assets::LoadSurfaceShader(stage, path);
	w.World().readonly_end();
	EXPECT_TRUE(queued.is_valid());

	const flecs::entity shader = engine::assets::FindPathAsset(w.World(), engine::assets::AssetType::Shader, path);
	ASSERT_TRUE(shader.is_valid());
	EXPECT_FALSE(shader.has<SurfaceInterface>());
	EXPECT_EQ(LinesWith(log.Output(), "'noise' can't be made on a stage").size(), 1U) << log.Output();

	engine::assets::ReadSurfaceInterface(shader);
	EXPECT_TRUE(shader.has<SurfaceInterface>());
}

// The shader's own line names the file, not the material: each key the material sets gets its own line naming both.
TEST(MaterialData, AMaterialWhoseShaderHasNoManifestEntryLogsEachKeyItSets) {
	const ShaderAssets assets("material_shader_unlisted_keys");
	const ScopedDefaultLogger log; // before the world, whose logger copies its sinks
	const test_support::EngineWorld w(assets.Root());
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Meadow", "components": {"material": {}, "shader": {
			"path": "shaders/grass/unlisted.wgsl",
			"flags": ["WIND"],
			"textures": {"noise": "textures/n.png"},
			"params": {"wind": 0.5}
		}}}
	]})");

	const std::string out = log.Output();
	for (const char* key : {"WIND", "noise", "wind"}) {
		const auto lines = LinesWith(out, std::string{"'"} + key + "'");
		ASSERT_EQ(lines.size(), 1U) << key << "\n" << out;
		EXPECT_NE(lines[0].find("Meadow"), std::string::npos) << lines[0];
	}
	EXPECT_FALSE(w.World().lookup("Meadow").has<SurfaceInputs>());
}

// Editing shaders.json and loading a level again needs no rebuild: the loader reads the manifest afresh.
TEST(MaterialData, LoadingALevelAgainRereadsAnEditedManifest) {
	const ShaderAssets assets("material_shader_reload");
	const test_support::EngineWorld w(assets.Root());
	constexpr auto kLevel = R"({"entities": [
		{"name": "Meadow", "components": {"material": {}, "shader": {"path": "shaders/grass/grass.wgsl"}}}
	]})";
	engine::level::LoadLevelFromSource(w.World(), kLevel);
	const flecs::entity shader = w.World().lookup("Meadow").target<UseShader>();
	const uint32_t version = shader.get<SurfaceInterface>().version;
	std::string edited = kGrassManifest;
	edited.replace(edited.find("0.3"), 3, "0.7");
	assets.Write("shaders/grass/shaders.json", edited);

	w.World().lookup("Meadow").destruct();
	engine::level::LoadLevelFromSource(w.World(), kLevel);

	const flecs::entity reloaded = w.World().lookup("Meadow").target<UseShader>();
	ASSERT_EQ(reloaded, shader);
	EXPECT_FLOAT_EQ(reloaded.get<SurfaceInterface>().entry.FindParam("wind")->value.x, 0.7F);
	EXPECT_NE(reloaded.get<SurfaceInterface>().version, version);
}

// A script sets the inputs on the material its entity draws with (MaterialSourceOf), as level JSON does.
TEST(MaterialData, AScriptSetsTheShadersFlagsParamsAndTexturesOnTheMaterial) {
	const ShaderAssets assets("material_shader_script");
	test_support::EngineWorld w(assets.Root());
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Grass", "components": {"material": {}, "shader": {"path": "shaders/grass/grass.wgsl", "flags": ["WIND"]}}}
	]})");
	const flecs::entity grass = w.World().lookup("Grass");
	const flecs::entity cube = w.World().entity("Cube").add<engine::render::RenderWith>(grass);
	w.World().entity().child_of(cube).set<engine::scripting::ScriptComponent>({.inline_source = R"(
		void Tick(Entity self, float dt) {
			self.SetSurfaceFlag("WIND", false);
			self.SetSurfaceFlag("SWAY", true);
			self.SetSurfaceParam("wind", vec4(0.9, 0, 0, 0));
			self.SetSurfaceTexture("noise", "textures/n.png");
		}
	)"});

	w.Step(3);

	EXPECT_EQ(grass.get<SurfaceInputs>().flags, (std::vector<std::string>{"SWAY"}));
	ASSERT_EQ(grass.get<SurfaceInputs>().params.size(), 1U);
	EXPECT_FLOAT_EQ(grass.get<SurfaceInputs>().params[0].value.x, 0.9F);
	const flecs::entity noise = grass.target(engine::assets::SurfaceTextureRole(w.World(), "noise"));
	ASSERT_TRUE(noise.is_valid());
	EXPECT_EQ(noise.get<AssetPath>().path, "textures/n.png") << "an asset path as Set<Role>(path) takes it";
	EXPECT_FALSE(cube.has<SurfaceInputs>());
}

TEST(MaterialData, ASurfaceShaderWithNoPathIsNoAsset) {
	const test_support::EngineWorld w;
	EXPECT_FALSE(engine::assets::LoadSurfaceShader(w.World(), ""));
}

TEST(MaterialData, ASpriteAtlasKeepsTheMaterialItsLevelAuthored) {
	const test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Sheet", "components": {
			"sprite_atlas": {"texture_path": "textures/tileset.png"},
			"material": {"color": [255, 255, 255, 255], "unlit": true, "cast_shadow": false}
		}}
	]})");
	const auto& material = w.World().lookup("Sheet").get<Material>();

	EXPECT_TRUE(material.unlit);
	EXPECT_FALSE(material.cast_shadow);
}

TEST(MaterialData, ASpriteAtlasWithNoMaterialGetsAWhiteOne) {
	const test_support::EngineWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Sheet", "components": {"sprite_atlas": {"texture_path": "textures/tileset.png"}}}
	]})");
	const auto& material = w.World().lookup("Sheet").get<Material>();

	EXPECT_EQ(material.color.r, 255);
	EXPECT_EQ(material.color.g, 255);
	EXPECT_EQ(material.color.b, 255);
	EXPECT_TRUE(w.World().lookup("Sheet").target<engine::render::Albedo>().is_valid());
}

} // namespace
