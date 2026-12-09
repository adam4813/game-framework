// Material data (ADR 0013): alpha testing and the unlit look are Material fields, and a material's own look is a
// surface shader file held through the UseShader Asset Role, so level JSON never names an engine GLSL shader.

#include <string>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::assets::AssetPath;
using engine::render::Material;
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
