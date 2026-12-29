// A material's own surface shader as the Renderer reads it (ADR 0013): extraction resolves the material's flags to
// the shader's own flag bits and its own textures to their Assets, the shader Asset's manifest entry rides in the
// Frame's asset list, each param (its value, or the manifest's default) is copied into the Frame, and the material
// block packs the color, the cutoff and each param at its WGSL offset. Headless, no GPU.

#include <cstring>
#include <string>
#include <tuple>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine/render/material_block.hpp"
#include "engine/render/part_material.hpp"
#include "engine_world.hpp"
#include "temp_directory.hpp"

using engine::render::CubePrimitive;
using engine::render::RenderFrame;
using engine::render::RenderMaterial;
using engine::render::RenderWith;
using engine::spatial::Transform;

namespace {

constexpr auto kGrassManifest = R"({ "shaders": [ {
	"path": "grass.wgsl",
	"flags": ["WIND", "SWAY"],
	"textures": ["noise", "mask"],
	"params": { "wind": { "type": "f32", "default": 0.3 }, "tint": { "type": "color", "default": [0, 0, 255, 255] } }
} ] })";

class GrassWorld {
public:
	explicit GrassWorld(const std::string& name) : dir_(name), world_(Write(dir_)) {
		world_.World().entity("Camera").set<Transform>({.position = {0, 0, 10}}).set<engine::render::Camera>({});
	}

	[[nodiscard]] flecs::world& World() const { return world_.World(); }
	[[nodiscard]] const RenderFrame& Frame() const { return World().get<RenderFrame>(); }
	void Step() { world_.Step(); }

	// The material the first item of `entity` draws with.
	[[nodiscard]] const RenderMaterial& MaterialOf(const flecs::entity entity) const {
		for (const auto& item : Frame().draws) {
			if (item.entity == entity.id()) return Frame().materials[item.material];
		}
		ADD_FAILURE() << "no draw for " << entity.name();
		return Frame().materials.front();
	}

	[[nodiscard]] flecs::entity Texture(const std::string& relative) const {
		return engine::assets::FindPathAsset(
			World(),
			engine::assets::AssetType::Texture,
			engine::assets::ResolveAsset(World(), relative)
		);
	}

private:
	static std::string Write(const test_support::TempDirectory& dir) {
		dir.Write("shaders/grass/shaders.json", kGrassManifest);
		dir.Write("shaders/grass/grass.wgsl", "// a stub: only the manifest is read here\n");
		return dir.Path().generic_string();
	}

	test_support::TempDirectory dir_;
	test_support::EngineWorld world_;
};

constexpr auto kMeadowLevel = R"({"entities": [
	{"name": "Meadow", "components": {
		"transform": {}, "cube": {}, "material": {},
		"shader": {
			"path": "shaders/grass/grass.wgsl",
			"flags": ["SWAY"],
			"textures": {"mask": "textures/mask.png"},
			"params": {"wind": 0.5}
		}
	}}
]})";

float FloatAt(const engine::render::MaterialBlock& block, const uint32_t offset) {
	float value = 0.0F;
	std::memcpy(&value, block.data() + offset, sizeof(value));
	return value;
}

} // namespace

TEST(SurfaceMaterial, ExtractionResolvesTheFlagsToTheShadersBitsAndTheTexturesToTheirAssets) {
	GrassWorld w("surface_material_inline");
	engine::level::LoadLevelFromSource(w.World(), kMeadowLevel);
	w.Step();

	const flecs::entity meadow = w.World().lookup("Meadow");
	const RenderMaterial& material = w.MaterialOf(meadow);
	EXPECT_EQ(material.surface_shader, meadow.target<engine::render::UseShader>().id());
	EXPECT_EQ(material.own_flags, 0b10U) << "SWAY is the manifest's second flag";
	EXPECT_EQ(material.textures[0], 0U) << "noise: none set";
	EXPECT_EQ(material.textures[1], w.Texture("textures/mask.png").id());
}

// The params are copies in the frame, one per param of the entry in its order (tint, wind): the material's value or
// the manifest's default. A scene switch may destroy the material before the Renderer reads them.
TEST(SurfaceMaterial, ExtractionCopiesEachParamOrItsDefaultIntoTheFrame) {
	GrassWorld w("surface_material_params");
	engine::level::LoadLevelFromSource(w.World(), kMeadowLevel);
	w.Step();

	const RenderMaterial& material = w.MaterialOf(w.World().lookup("Meadow"));
	ASSERT_EQ(material.param_count, 2U);
	ASSERT_LE(material.first_param + 2U, w.Frame().surface_params.size());
	EXPECT_EQ(w.Frame().surface_params[material.first_param], glm::vec4(0.0F, 0.0F, 1.0F, 1.0F)) << "tint's default";
	EXPECT_FLOAT_EQ(w.Frame().surface_params[material.first_param + 1].x, 0.5F) << "wind as the level set it";
}

TEST(SurfaceMaterial, AMaterialEntitysInputsReachEveryEntityRenderingWithIt) {
	GrassWorld w("surface_material_shared");
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Grass", "components": {"material": {}, "shader": {
			"path": "shaders/grass/grass.wgsl", "flags": ["WIND", "SWAY"], "textures": {"noise": "textures/n.png"}
		}}}
	]})");
	const flecs::entity grass = w.World().lookup("Grass");
	const flecs::entity a = w.World().entity().set<Transform>({}).set<CubePrimitive>({}).add<RenderWith>(grass);
	const flecs::entity b = w.World().entity().set<Transform>({}).set<CubePrimitive>({}).add<RenderWith>(grass);
	w.Step();

	EXPECT_EQ(&w.MaterialOf(a), &w.MaterialOf(b));
	EXPECT_EQ(w.MaterialOf(a).own_flags, 0b11U);
	EXPECT_EQ(w.MaterialOf(a).textures[0], w.Texture("textures/n.png").id());
}

TEST(SurfaceMaterial, TheShaderAssetsManifestEntryIsInTheFramesAssetList) {
	GrassWorld w("surface_material_assets");
	engine::level::LoadLevelFromSource(w.World(), kMeadowLevel);
	w.Step();

	const flecs::entity shader = w.World().lookup("Meadow").target<engine::render::UseShader>();
	const auto found = std::ranges::find(w.Frame().assets, shader.id(), &engine::render::FrameAsset::id);
	ASSERT_NE(found, w.Frame().assets.end());
	ASSERT_NE(found->data, nullptr);
	const auto* surface = static_cast<const engine::assets::SurfaceInterface*>(found->data);
	EXPECT_EQ(surface->entry.path, "grass.wgsl");
	EXPECT_EQ(found->version, surface->version);
	ASSERT_NE(found->path, nullptr);
}

// A scene switched at the end of the Frame (the Remote API's) changes the world between extraction and drawing: the old
// scene's Assets lose their last user, and the new scene loads its own. The Renderer still reads the old Frame.
TEST(SurfaceMaterial, TheFramesAssetsStayReadableWhenTheSceneChangesBeforeTheDraw) {
	GrassWorld w("surface_material_scene_change");
	engine::level::LoadLevelFromSource(w.World(), kMeadowLevel);
	w.Step();
	const flecs::entity meadow = w.World().lookup("Meadow");
	const flecs::entity shader = meadow.target<engine::render::UseShader>();
	const flecs::entity mask = w.Texture("textures/mask.png");

	meadow.destruct();
	for (int i = 0; i < 100; ++i) {
		std::ignore = engine::assets::LoadTexture(w.World(), "textures/next_scene_" + std::to_string(i) + ".png");
	}

	const auto in_frame = [&](const flecs::entity asset) {
		return *std::ranges::find(w.Frame().assets, asset.id(), &engine::render::FrameAsset::id);
	};
	ASSERT_TRUE(shader.is_alive());
	EXPECT_EQ(in_frame(shader).data, &shader.get<engine::assets::SurfaceInterface>());
	EXPECT_EQ(in_frame(shader).path, &shader.get<engine::assets::AssetPath>().path);
	ASSERT_TRUE(mask.is_alive());
	EXPECT_EQ(in_frame(mask).data, &mask.get<engine::assets::ImageData>());
	EXPECT_EQ(in_frame(mask).path, &mask.get<engine::assets::AssetPath>().path);
}

TEST(SurfaceMaterial, TheBlockPacksTheMaterialAndEachParamOrItsDefaultAtItsOffset) {
	GrassWorld w("surface_material_block");
	engine::level::LoadLevelFromSource(w.World(), kMeadowLevel);
	w.Step();
	const flecs::entity shader = w.World().lookup("Meadow").target<engine::render::UseShader>();
	const auto& entry = shader.get<engine::assets::SurfaceInterface>().entry;
	RenderMaterial material = w.MaterialOf(w.World().lookup("Meadow"));
	material.fields.color = {.r = 255, .g = 0, .b = 51, .a = 255};
	material.fields.alpha_cutoff = 0.25F;
	material.fields.metallic = 0.75F;
	material.fields.roughness = 0.125F;
	material.fields.normal_scale = 2.0F;
	material.fields.occlusion_strength = 0.5F;
	material.fields.emissive = {.r = 0, .g = 51, .b = 255, .a = 255};
	material.fields.emissive_strength = 10.0F;

	std::vector<glm::vec4> params = w.Frame().surface_params;
	params[material.first_param] = {0.0F, 0.2F, 1.0F, 0.2F}; // tint

	const engine::render::MaterialBlock block = engine::render::PackMaterialBlock(material, &entry, params);

	EXPECT_FLOAT_EQ(FloatAt(block, 0), 1.0F);
	EXPECT_NEAR(FloatAt(block, 8), 0.0331F, 1e-4F) << "51 of 255, sRGB-encoded, is 3.3 % light";
	EXPECT_NEAR(FloatAt(block, 20), 0.331F, 1e-3F) << "emissive: the light of 51, times the strength";
	EXPECT_FLOAT_EQ(FloatAt(block, 24), 10.0F);
	EXPECT_FLOAT_EQ(FloatAt(block, 28), 0.25F);
	EXPECT_FLOAT_EQ(FloatAt(block, 32), 0.75F);
	EXPECT_FLOAT_EQ(FloatAt(block, 36), 0.125F);
	EXPECT_FLOAT_EQ(FloatAt(block, 40), 2.0F);
	EXPECT_FLOAT_EQ(FloatAt(block, 44), 0.5F);
	// Params in name order after the engine's 48 bytes: tint (color), then wind (f32 at 64).
	EXPECT_NEAR(FloatAt(block, 48 + 4), 0.0331F, 1e-4F) << "tint is a color too";
	EXPECT_FLOAT_EQ(FloatAt(block, 48 + 8), 1.0F);
	EXPECT_FLOAT_EQ(FloatAt(block, 48 + 12), 0.2F) << "alpha isn't encoded";
	EXPECT_FLOAT_EQ(FloatAt(block, 64), 0.5F) << "wind as the level set it, not the default 0.3";
}

TEST(SurfaceMaterial, TheStandardShaderBlockIsTheMaterialAlone) {
	RenderMaterial material;
	material.fields.color = {.r = 0, .g = 255, .b = 0, .a = 128};
	material.fields.alpha_cutoff = 0.5F;

	const engine::render::MaterialBlock block = engine::render::PackMaterialBlock(material, nullptr, {});

	EXPECT_FLOAT_EQ(FloatAt(block, 4), 1.0F);
	EXPECT_NEAR(FloatAt(block, 12), 128.0F / 255.0F, 1e-6F);
	EXPECT_FLOAT_EQ(FloatAt(block, 28), 0.5F);
}

TEST(SurfaceMaterial, AModelPartTakesTheShaderAndItsInputsFromWhicheverMaterialNamesIt) {
	const RenderMaterial entity{
		.surface_shader = 7,
		.own_flags = 0b1U,
		.textures = {11},
		.first_param = 3,
		.param_count = 2,
	};
	const RenderMaterial part{.surface_shader = 9, .own_flags = 0b10U, .textures = {13}};

	const RenderMaterial both = engine::render::MaterialForPart(entity, part);
	const RenderMaterial part_only = engine::render::MaterialForPart(RenderMaterial{}, part);

	EXPECT_EQ(both.surface_shader, 7U);
	EXPECT_EQ(both.own_flags, 0b1U);
	EXPECT_EQ(both.textures[0], 11U);
	EXPECT_EQ(both.first_param, 3U);
	EXPECT_EQ(both.param_count, 2U);
	EXPECT_EQ(part_only.surface_shader, 9U);
	EXPECT_EQ(part_only.own_flags, 0b10U);
	EXPECT_EQ(part_only.textures[0], 13U);
	EXPECT_EQ(part_only.param_count, 0U);
}
