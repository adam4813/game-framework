// Extraction (ADR 0010): each Frame the RenderFrame singleton holds the whole 3D Frame as plain data. These tests run
// a headless world one Frame at a time and read what would be drawn from the singleton, with no GPU and no Renderer.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include "engine/engine.hpp"
#include "engine/render/part_material.hpp"
#include "engine_world.hpp"
#include "gltf_writer.hpp"

using engine::render::Albedo;
using engine::render::CapsulePrimitive;
using engine::render::CubePrimitive;
using engine::render::DirectionalLight;
using engine::render::DrawItem;
using engine::render::DrawShape;
using engine::render::Hidden;
using engine::render::LightKind;
using engine::render::Material;
using engine::render::PointLight;
using engine::render::QuadPrimitive;
using engine::render::RenderFrame;
using engine::render::RenderWith;
using engine::render::SpherePrimitive;
using engine::render::Translucent;
using engine::render::UseMesh;
using engine::spatial::Transform;
namespace draw_flags = engine::render::draw_flags;

namespace {

// A headless world with a camera at z = 10 looking down -Z.
struct ExtractionWorld : test_support::EngineWorld {
	flecs::entity camera =
		World().entity("Camera").set<Transform>({.position = {0, 0, 10}}).set<engine::render::Camera>({});

	[[nodiscard]] const RenderFrame& Frame() const { return World().get<RenderFrame>(); }

	// The frame's items for `entity`, in order.
	[[nodiscard]] std::vector<DrawItem> DrawsOf(const flecs::entity entity) const {
		std::vector<DrawItem> found;
		std::ranges::copy_if(Frame().draws, std::back_inserter(found), [&](const DrawItem& d) {
			return d.entity == entity.id();
		});
		return found;
	}

	// The texture Asset a level's "path": `path` names.
	[[nodiscard]] flecs::entity_t Texture(const std::string& path) const {
		return engine::assets::LoadTexture(World(), path).id();
	}

	[[nodiscard]] flecs::entity Cube(const glm::vec3 position = {0, 0, 0}) const {
		return World().entity().set<Transform>({.position = position}).set<CubePrimitive>({}).set<Material>({});
	}
};

const engine::render::FrameAsset* AssetOf(const RenderFrame& frame, const flecs::entity asset) {
	const auto it = std::ranges::find(frame.assets, asset.id(), &engine::render::FrameAsset::id);
	return it == frame.assets.end() ? nullptr : &*it;
}

TEST(RenderExtraction, AnOffScreenEntityIsStillInDraws) {
	ExtractionWorld w;
	const auto behind = w.Cube({0, 0, 50}); // behind the camera
	const auto far = w.Cube({1000, 0, 0});

	w.Step();

	EXPECT_EQ(w.DrawsOf(behind).size(), 1U);
	EXPECT_EQ(w.DrawsOf(far).size(), 1U);
}

TEST(RenderExtraction, EachShapeIsOneItemWithItsOwnSizeOutsideTheTransform) {
	ExtractionWorld w;
	const auto cube = w.World().entity().set<Transform>({}).set<CubePrimitive>({{1, 2, 3}}).set<Material>({});
	const auto sphere = w.World().entity().set<Transform>({}).set<SpherePrimitive>({2.0F}).set<Material>({});
	const auto quad = w.World().entity().set<Transform>({}).set<QuadPrimitive>({{4, 6}}).set<Material>({});
	const auto capsule =
		w.World().entity().set<Transform>({}).set<CapsulePrimitive>({.radius = 0.5F, .height = 3.0F}).set<Material>({});

	w.Step();

	const auto expect_shape = [&](const flecs::entity e, const DrawShape shape, const glm::vec3 size) {
		const auto draws = w.DrawsOf(e);
		ASSERT_EQ(draws.size(), 1U);
		EXPECT_EQ(draws[0].shape, shape);
		EXPECT_EQ(draws[0].shape_size, size);
		EXPECT_EQ(draws[0].transform, glm::mat4(1.0F)); // the size isn't folded into the transform
		EXPECT_EQ(draws[0].part, 0U);
		EXPECT_EQ(draws[0].extra, engine::render::kNoExtra);
	};
	expect_shape(cube, DrawShape::Cube, {1, 2, 3});
	expect_shape(sphere, DrawShape::Sphere, {2, 2, 2});
	expect_shape(quad, DrawShape::Quad, {4, 0, 6});
	expect_shape(capsule, DrawShape::Capsule, {0.5F, 3.0F, 0.5F});
}

TEST(RenderExtraction, AShapesBoundsSurroundItInTheWorld) {
	ExtractionWorld w;
	const auto sphere = w.World()
							.entity()
							.set<Transform>({.position = {3, 4, 5}, .scale = {2, 2, 2}})
							.set<SpherePrimitive>({1.5F})
							.set<Material>({});
	const auto capsule = w.World()
							 .entity()
							 .set<Transform>({.position = {-1, 0, 0}})
							 .set<CapsulePrimitive>({.radius = 0.5F, .height = 2.0F})
							 .set<Material>({});

	w.Step();

	const DrawItem s = w.DrawsOf(sphere).at(0);
	EXPECT_EQ(s.bounds.center, glm::vec3(3, 4, 5));
	EXPECT_FLOAT_EQ(s.bounds.radius, 3.0F);
	const DrawItem c = w.DrawsOf(capsule).at(0);
	EXPECT_EQ(c.bounds.center, glm::vec3(-1, 0, 0));
	EXPECT_FLOAT_EQ(c.bounds.radius, 1.5F); // half the height plus a hemisphere
}

TEST(RenderExtraction, AModelIsOneItemPerPartInFileOrderEachBoundedByItsPart) {
	ExtractionWorld w;
	const std::string path = test_support::WritePartsGlb("parts.glb", 2).string();
	const auto mesh = engine::assets::LoadMesh(w.World(), path);
	const auto model = w.World().entity().set<Transform>({.position = {5, 0, 0}}).set<Material>({}).add<UseMesh>(mesh);

	w.Step();

	const auto draws = w.DrawsOf(model);
	ASSERT_EQ(draws.size(), 2U);
	for (uint32_t part = 0; part < 2; ++part) {
		EXPECT_EQ(draws[part].shape, DrawShape::Mesh);
		EXPECT_EQ(draws[part].mesh, mesh.id());
		EXPECT_EQ(draws[part].part, part);
		EXPECT_EQ(draws[part].extra, engine::render::kNoExtra);
		EXPECT_EQ(draws[part].transform, glm::translate(glm::mat4(1.0F), {5, 0, 0}));
	}
	// Part k is the unit quad from (0, 2k) to (1, 2k + 1), here moved 5 along x.
	EXPECT_EQ(draws[0].bounds.center, glm::vec3(5.5F, 0.5F, 0.0F));
	EXPECT_EQ(draws[1].bounds.center, glm::vec3(5.5F, 2.5F, 0.0F));
	EXPECT_FLOAT_EQ(draws[1].bounds.radius, std::sqrt(2.0F) / 2.0F);
}

TEST(RenderExtraction, ASkinnedModelHasASkinsEntryWithItsPose) {
	ExtractionWorld w;
	const std::string path = test_support::WriteQuadGlb("skinned.glb", {{.name = "A"}, {.name = "B"}}).string();
	const auto set = engine::assets::LoadAnimationSet(w.World(), path);
	const auto model = w.World()
						   .entity()
						   .set<Transform>({})
						   .set<Material>({})
						   .add<UseMesh>(engine::assets::LoadMesh(w.World(), path))
						   .add<engine::animation::UseAnimationSet>(set)
						   .set<engine::animation::AnimationPlayer>({.clip = "B", .playing = false});

	w.Step();

	const auto draws = w.DrawsOf(model);
	ASSERT_EQ(draws.size(), 1U);
	ASSERT_LT(draws[0].extra, w.Frame().skins.size());
	const auto& skin = w.Frame().skins[draws[0].extra];
	EXPECT_EQ(skin.mesh, draws[0].mesh);
	EXPECT_EQ(skin.entity, model.id());
	EXPECT_EQ(skin.joint_count, 2U); // the file has no skin of its own: its rigid one's root and the quad's node
}

TEST(RenderExtraction, AModelWithNoMaterialOrAFailedAnimationSetIsNotDrawnAsToday) {
	ExtractionWorld w;
	const std::string path = test_support::WriteQuadGlb("bare.glb").string();
	const auto bare = w.World().entity().set<Transform>({}).add<UseMesh>(engine::assets::LoadMesh(w.World(), path));
	const auto broken =
		w.World()
			.entity()
			.set<Transform>({})
			.set<Material>({})
			.add<UseMesh>(engine::assets::LoadMesh(w.World(), path))
			.add<engine::animation::UseAnimationSet>(engine::assets::LoadAnimationSet(w.World(), "missing/clips.glb"));

	w.Step();

	EXPECT_TRUE(w.DrawsOf(bare).empty());
	EXPECT_TRUE(w.DrawsOf(broken).empty());
}

TEST(RenderExtraction, ARuntimeMeshDrawsItsAssetWhoseVersionIsInTheAssetList) {
	ExtractionWorld w;
	const auto mesh =
		engine::assets::CreateMesh(w.World(), {.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, .indices = {0, 1, 2}});
	const auto e = w.World().entity().set<Transform>({}).set<Material>({}).add<UseMesh>(mesh);
	engine::assets::UpdateMeshUVs(mesh, {{0, 0}, {1, 0}, {0, 1}});
	engine::assets::UpdateMeshUVs(mesh, {{0, 0}, {1, 0}, {1, 1}});

	w.Step();

	const auto draws = w.DrawsOf(e);
	ASSERT_EQ(draws.size(), 1U);
	EXPECT_EQ(draws[0].mesh, mesh.id());
	const auto* asset = AssetOf(w.Frame(), mesh);
	ASSERT_NE(asset, nullptr);
	EXPECT_EQ(asset->kind, engine::assets::AssetType::Mesh);
	EXPECT_EQ(asset->version, 2U);
	EXPECT_EQ(asset->data, &mesh.get<engine::assets::MeshData>());
	EXPECT_EQ(asset->path, nullptr);
}

// A model of two triangles, each its own part: part 0 with material "Red", part 1 with "Glass" (blended, double-sided).
struct TwoMaterialModel {
	std::filesystem::path file;

	TwoMaterialModel() {
		test_support::GlbBuilder glb;
		const std::string positions = std::to_string(glb.Floats({0, 0, 0, 1, 0, 0, 1, 1, 0}, "VEC3"));
		file = glb.Write(
			"two_materials.glb",
			R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[)"
			R"({"attributes":{"POSITION":)"
				+ positions
				+ R"(},"material":0},{"attributes":{"POSITION":)"
				+ positions
				+ R"(},"material":1}]}],"materials":[)"
				  R"({"name":"Red","pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},)"
				  R"({"name":"Glass","alphaMode":"BLEND","doubleSided":true,)"
				  R"("pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1]}}])"
		);
	}
};

TEST(RenderExtraction, EachModelPartCarriesItsMaterialAssetAndTheFrameItsMesh) {
	ExtractionWorld w;
	const TwoMaterialModel model;
	const auto mesh = engine::assets::LoadMesh(w.World(), model.file.string());
	const auto e = w.World().entity().set<Transform>({}).set<Material>({}).add<UseMesh>(mesh);

	w.Step();

	const auto draws = w.DrawsOf(e);
	ASSERT_EQ(draws.size(), 2U);
	const auto& materials = w.Frame().materials;
	ASSERT_LT(draws[0].part_material, materials.size());
	ASSERT_LT(draws[1].part_material, materials.size());
	EXPECT_EQ(materials[draws[0].part_material].fields.color.r, 255);
	EXPECT_EQ(materials[draws[0].part_material].fields.color.b, 0);
	EXPECT_EQ(materials[draws[1].part_material].fields.color.b, 255);
	EXPECT_TRUE(materials[draws[1].part_material].fields.double_sided);
	// The entity's own material stays its own entry; a blended glTF material makes its part translucent.
	EXPECT_NE(draws[0].material, draws[0].part_material);
	EXPECT_EQ(draws[0].flags & draw_flags::kTranslucent, 0U);
	EXPECT_NE(draws[1].flags & draw_flags::kTranslucent, 0U);

	const auto* asset = AssetOf(w.Frame(), mesh);
	ASSERT_NE(asset, nullptr);
	EXPECT_EQ(asset->data, nullptr); // a model file, not a runtime mesh
	EXPECT_EQ(asset->model, &mesh.get<engine::assets::MeshAsset>());
	EXPECT_EQ(asset->parts, &mesh.get<engine::assets::MeshParts>());
}

TEST(RenderExtraction, AShapeAndARuntimeMeshHaveNoPartMaterial) {
	ExtractionWorld w;
	const auto cube = w.Cube();
	const auto runtime =
		engine::assets::CreateMesh(w.World(), {.positions = {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, .indices = {0, 1, 2}});
	const auto e = w.World().entity().set<Transform>({}).set<Material>({}).add<UseMesh>(runtime);

	w.Step();

	EXPECT_EQ(w.DrawsOf(cube).at(0).part_material, engine::render::kNoPartMaterial);
	EXPECT_EQ(w.DrawsOf(e).at(0).part_material, engine::render::kNoPartMaterial);
	EXPECT_EQ(AssetOf(w.Frame(), runtime)->parts, &runtime.get<engine::assets::MeshParts>());
}

TEST(RenderExtraction, ALevelEditOfAModelsMaterialAssetChangesOnlyItsPart) {
	ExtractionWorld w;
	const TwoMaterialModel model;
	w.World().set<engine::core::AssetRoot>({model.file.parent_path().string()});
	const std::string file = model.file.filename().string();
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [{"name": "Robot", "components": {"transform": {}, "material": {}, "mesh": {"path": ")"
			+ file
			+ R"("}}}], "assets": {")"
			+ file
			+ R"(#material/Red": {"material": {"color": [0, 255, 0, 255], "unlit": true}}}})"
	);

	w.Step();

	const auto draws = w.DrawsOf(w.World().lookup("Robot"));
	ASSERT_EQ(draws.size(), 2U);
	const auto& red = w.Frame().materials.at(draws[0].part_material).fields;
	EXPECT_EQ(red.color.r, 0);
	EXPECT_EQ(red.color.g, 255);
	EXPECT_TRUE(red.unlit);
	// Fields the edit leaves out keep the file's values; the other part is untouched.
	const auto& glass = w.Frame().materials.at(draws[1].part_material).fields;
	EXPECT_EQ(glass.color.b, 255);
	EXPECT_FALSE(glass.unlit);
	EXPECT_TRUE(glass.double_sided);
}

TEST(RenderExtraction, ALevelEditOfOnePartsMapsLeavesTheOtherPartAlone) {
	ExtractionWorld w;
	const TwoMaterialModel model;
	w.World().set<engine::core::AssetRoot>({model.file.parent_path().string()});
	const std::string file = model.file.filename().string();
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [{"name": "Robot", "components": {"transform": {}, "material": {}, "mesh": {"path": ")"
			+ file
			+ R"("}}}], "assets": {")"
			+ file
			+ R"(#material/Red": {"normal_map": {"path": "n.png"}, "orm_map": {"path": "o.png"},
				"emissive_map": {"path": "e.png"}}}})"
	);

	w.Step();

	const auto draws = w.DrawsOf(w.World().lookup("Robot"));
	ASSERT_EQ(draws.size(), 2U);
	const auto red = engine::render::DrawnMaterial(w.Frame(), draws[0]);
	EXPECT_EQ(red.normal_map, w.Texture("n.png"));
	EXPECT_EQ(red.orm_map, w.Texture("o.png"));
	EXPECT_EQ(red.emissive_map, w.Texture("e.png"));
	const auto glass = engine::render::DrawnMaterial(w.Frame(), draws[1]);
	EXPECT_EQ(glass.normal_map, 0U);
	EXPECT_EQ(glass.orm_map, 0U);
	EXPECT_EQ(glass.emissive_map, 0U);
}

TEST(RenderExtraction, AnEntitysOwnMapsReplaceEveryPartsFromLevelJsonAndFromAScript) {
	ExtractionWorld w;
	const TwoMaterialModel model;
	w.World().set<engine::core::AssetRoot>({model.file.parent_path().generic_string()});
	const std::string file = model.file.filename().string();
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [
			{"name": "Authored", "components": {"transform": {}, "material": {}, "mesh": {"path": ")"
			+ file
			+ R"("}, "normal_map": {"path": "n.png"}, "orm_map": {"path": "o.png"}, "emissive_map": {"path": "e.png"}}},
			{"name": "Scripted", "components": {"transform": {}, "material": {}, "mesh": {"path": ")"
			+ file
			+ R"("}}}],
			"assets": {")"
			+ file
			+ R"(#material/Red": {"normal_map": {"path": "part.png"}, "orm_map": {"path": "part.png"},
				"emissive_map": {"path": "part.png"}}}})"
	);
	w.World()
		.entity()
		.child_of(w.World().lookup("Scripted"))
		.set<engine::scripting::ScriptComponent>(
			{.inline_source = "void Tick(Entity self, float dt) { self.SetNormalMap(\""
							  + engine::core::ResolvePath(w.World().get<engine::core::AssetRoot>(), "n.png")
							  + "\"); self.SetOrmMap(\""
							  + engine::core::ResolvePath(w.World().get<engine::core::AssetRoot>(), "o.png")
							  + "\"); self.SetEmissiveMap(\""
							  + engine::core::ResolvePath(w.World().get<engine::core::AssetRoot>(), "e.png")
							  + "\"); }"}
		);

	w.Step(3);

	for (const char* name : {"Authored", "Scripted"}) {
		const auto draws = w.DrawsOf(w.World().lookup(name));
		ASSERT_EQ(draws.size(), 2U) << name;
		for (const auto& draw : draws) {
			const auto drawn = engine::render::DrawnMaterial(w.Frame(), draw);
			EXPECT_EQ(drawn.normal_map, w.Texture("n.png")) << name;
			EXPECT_EQ(drawn.orm_map, w.Texture("o.png")) << name;
			EXPECT_EQ(drawn.emissive_map, w.Texture("e.png")) << name;
		}
	}
}

TEST(RenderExtraction, ALevelEditOfAnAssetNoEntityLoadedIsIgnored) {
	const ExtractionWorld w;
	EXPECT_NO_FATAL_FAILURE(
		engine::level::LoadLevelFromSource(
			w.World(),
			R"({"assets": {"models/none.glb#material/Red": {"material": {"unlit": true}}}})"
		)
	);
}

TEST(RenderExtraction, TranslucentAndMaterialFieldsBecomeFlags) {
	ExtractionWorld w;
	const auto plain = w.Cube();
	const auto glass = w.Cube().add<Translucent>();
	const auto flat = w.World().entity().set<Transform>({}).set<CubePrimitive>({}).set<Material>(
		{.cast_shadow = false, .unlit = true, .double_sided = true}
	);

	w.Step();

	EXPECT_EQ(w.DrawsOf(plain).at(0).flags, draw_flags::kCastsShadow);
	EXPECT_EQ(w.DrawsOf(glass).at(0).flags, draw_flags::kCastsShadow | draw_flags::kTranslucent);
	EXPECT_EQ(w.DrawsOf(flat).at(0).flags, draw_flags::kUnlit | draw_flags::kDoubleSided);
}

TEST(RenderExtraction, EntitiesRenderingWithOneMaterialEntityShareOneMaterial) {
	ExtractionWorld w;
	const auto texture = engine::assets::CreateImage(w.World(), 1, 1, {255, 0, 0, 255});
	const auto material =
		w.World().entity().set<Material>({.color = {.r = 9, .g = 8, .b = 7, .a = 255}}).add<Albedo>(texture);
	const auto a = w.World().entity().set<Transform>({}).set<CubePrimitive>({}).add<RenderWith>(material);
	const auto b = w.World().entity().set<Transform>({}).set<SpherePrimitive>({}).add<RenderWith>(material);

	w.Step();

	const uint32_t index = w.DrawsOf(a).at(0).material;
	EXPECT_EQ(w.DrawsOf(b).at(0).material, index);
	EXPECT_EQ(w.Frame().materials.size(), 1U);
	EXPECT_EQ(w.Frame().materials[index].fields.color.r, 9);
	EXPECT_EQ(w.Frame().materials[index].albedo, texture.id());
}

TEST(RenderExtraction, EachInlineMaterialIsItsOwnEntry) {
	ExtractionWorld w;
	const auto red = w.World().entity().set<Transform>({}).set<CubePrimitive>({}).set<Material>(
		{.color = {.r = 255, .g = 0, .b = 0, .a = 255}}
	);
	const auto blue = w.World().entity().set<Transform>({}).set<CubePrimitive>({}).set<Material>(
		{.color = {.r = 0, .g = 0, .b = 255, .a = 255}}
	);

	w.Step();

	const auto& materials = w.Frame().materials;
	EXPECT_EQ(materials.at(w.DrawsOf(red).at(0).material).fields.color.r, 255);
	EXPECT_EQ(materials.at(w.DrawsOf(blue).at(0).material).fields.color.b, 255);
}

TEST(RenderExtraction, AMaterialInheritsItsPrefabsTexturesAndAChildItsParentsMaterial) {
	ExtractionWorld w;
	const auto texture = engine::assets::CreateImage(w.World(), 1, 1, {255, 0, 0, 255});
	const auto base = w.World().prefab().set<Material>({.alpha_cutoff = 0.5F}).add<Albedo>(texture);
	const auto material = w.World().entity().is_a(base);
	const auto parent = w.World().entity().set<Transform>({}).add<RenderWith>(material);
	const auto child = w.World().entity().child_of(parent).set<Transform>({}).set<CubePrimitive>({});

	w.Step();

	const auto& resolved = w.Frame().materials.at(w.DrawsOf(child).at(0).material);
	EXPECT_EQ(resolved.albedo, texture.id());
	EXPECT_FLOAT_EQ(resolved.fields.alpha_cutoff, 0.5F);
}

TEST(RenderExtraction, LightsAreCompleteAndUnsortedInAuthoredUnits) {
	ExtractionWorld w;
	const auto sun = w.World().entity().set<DirectionalLight>({.direction = {0, -1, 0}, .intensity = 2.0F});
	const auto near = w.World().entity().set<Transform>({.position = {0, 0, 0}}).set<PointLight>({.intensity = 0.5F});
	const auto far = w.World()
						 .entity()
						 .set<Transform>({.position = {5000, 0, 0}})
						 .set<PointLight>({.intensity = 9.0F, .range = 12.0F});

	w.Step();

	const auto& lights = w.Frame().lights;
	ASSERT_EQ(lights.size(), 3U);
	const auto find = [&](const flecs::entity e) {
		return *std::ranges::find(lights, e.id(), &engine::render::RenderLight::id);
	};
	EXPECT_EQ(find(sun).kind, LightKind::Directional);
	EXPECT_EQ(find(sun).direction, glm::vec3(0, -1, 0));
	EXPECT_FLOAT_EQ(find(sun).intensity, 2.0F);
	EXPECT_EQ(find(near).kind, LightKind::Point);
	EXPECT_FLOAT_EQ(find(near).intensity, 0.5F);
	EXPECT_EQ(find(far).position, glm::vec3(5000, 0, 0)); // nowhere near the view, still listed
	EXPECT_FLOAT_EQ(find(far).range, 12.0F);
}

TEST(RenderExtraction, TheEnvironmentsVersionFollowsEveryFieldButIntensity) {
	using engine::render::Environment;
	ExtractionWorld w;
	const auto version_after = [&w](const Environment& environment) {
		w.World().set<Environment>(environment);
		w.Step();
		return w.Frame().environment.version;
	};
	Environment light{};
	const uint32_t first = version_after(light);

	light.intensity = 2.0F;
	EXPECT_EQ(version_after(light), first);
	EXPECT_FLOAT_EQ(w.Frame().environment.intensity, 2.0F);

	light.sky.b = 1;
	EXPECT_EQ(version_after(light), first + 1);
	light.horizon.g = 2;
	EXPECT_EQ(version_after(light), first + 2);
	light.ground.r = 3;
	EXPECT_EQ(version_after(light), first + 3);
	light.rotation = 1.0F;
	EXPECT_EQ(version_after(light), first + 4);
	light.draw_background = true;
	EXPECT_EQ(version_after(light), first + 4);
	EXPECT_TRUE(w.Frame().environment.draw_background);

	// A scene switch that ends with the same light.
	w.World().remove<Environment>();
	EXPECT_EQ(version_after(light), first + 4);

	w.World().remove<Environment>();
	w.Step();
	EXPECT_EQ(w.Frame().environment.version, first + 5);
	EXPECT_EQ(w.Frame().environment.sky, Environment{}.sky);
}

TEST(RenderExtraction, TheEnvironmentsVersionFollowsItsImage) {
	ExtractionWorld w;
	w.Step();
	const uint32_t first = w.Frame().environment.version;
	const flecs::entity holder = w.World().entity<engine::render::Environment>();
	const flecs::entity image = engine::assets::CreateImage(w.World(), 0, 0, {});
	image.set<engine::assets::ImageData>({.width = 1, .height = 1, .light = {glm::vec3{2.0F}}});

	holder.add<engine::render::EnvironmentImage>(image);
	w.Step(2);
	EXPECT_EQ(w.Frame().environment.version, first + 1);
	EXPECT_EQ(w.Frame().environment.image, image.id());

	++image.get_mut<engine::assets::ImageData>().version;
	w.Step(2);
	EXPECT_EQ(w.Frame().environment.version, first + 2);

	image.destruct();
	w.Step();
	EXPECT_EQ(w.Frame().environment.version, first + 3);
	EXPECT_EQ(w.Frame().environment.image, 0U);
}

TEST(RenderExtraction, ViewsListTheFirstCameraOnly) {
	ExtractionWorld w;
	w.World().entity("Second").set<Transform>({.position = {9, 9, 9}}).set<engine::render::Camera>({});

	w.Step();

	const auto& views = w.Frame().views;
	ASSERT_EQ(views.size(), 1U);
	EXPECT_EQ(views[0].id, w.camera.id());
	// At z = 10 looking down -Z, the view matrix moves the world 10 along -Z.
	EXPECT_EQ(views[0].view, glm::translate(glm::mat4(1.0F), {0, 0, -10}));
	EXPECT_EQ(views[0].viewport, glm::ivec4(0, 0, 1280, 720));
}

TEST(RenderExtraction, AssetsListEveryLiveAssetAndDropADestroyedOne) {
	ExtractionWorld w;
	const auto image = engine::assets::CreateImage(w.World(), 2, 1, {0, 0, 0, 255, 255, 255, 255, 255});
	const auto shader = engine::assets::LoadSurfaceShader(w.World(), "shaders/water.wgsl");
	w.World().entity().set<Material>({}).add<engine::render::UseShader>(shader);

	w.Step();

	const auto* listed = AssetOf(w.Frame(), image);
	ASSERT_NE(listed, nullptr);
	EXPECT_EQ(listed->kind, engine::assets::AssetType::Texture);
	EXPECT_EQ(listed->data, &image.get<engine::assets::ImageData>());
	const auto* shader_asset = AssetOf(w.Frame(), shader);
	ASSERT_NE(shader_asset, nullptr);
	EXPECT_EQ(shader_asset->kind, engine::assets::AssetType::Shader);
	ASSERT_NE(shader_asset->path, nullptr);
	EXPECT_EQ(*shader_asset->path, "./shaders/water.wgsl");

	image.destruct();
	w.Step();

	EXPECT_EQ(AssetOf(w.Frame(), image), nullptr);
}

TEST(RenderExtraction, TheFrameIsRebuiltEachFrameNotAppended) {
	ExtractionWorld w;
	const auto cube = w.Cube();

	w.Step(3);

	EXPECT_EQ(w.DrawsOf(cube).size(), 1U);
	EXPECT_EQ(w.Frame().views.size(), 1U);
}

TEST(RenderExtraction, WhilePausedExtractionStillShowsANonPausableMover) {
	ExtractionWorld w;
	const auto cube = w.Cube();
	w.World()
		.system<Transform>("SlideCube")
		.kind(flecs::OnUpdate)
		.each([cube](const flecs::entity e, Transform& t) {
			if (e == cube) t.position.x += 1.0F;
		})
		.add<engine::scene::GameScene>(); // not Pausable
	w.World().add<engine::scene::Paused>();

	w.Step(2);

	EXPECT_FLOAT_EQ(w.DrawsOf(cube).at(0).transform[3].x, 2.0F);
}

// A parent cube with a child cube, a grandchild cube under that, a point light under the parent and a directional light
// under the child: the subtree Hidden covers.
struct Family {
	flecs::entity parent;
	flecs::entity child;
	flecs::entity grandchild;
	flecs::entity lamp;
	flecs::entity sun;

	explicit Family(const ExtractionWorld& w) :
			parent(w.Cube()), child(w.Cube().child_of(parent)), grandchild(w.Cube().child_of(child)),
			lamp(w.World().entity().child_of(parent).set<Transform>({}).set<PointLight>({})),
			sun(w.World().entity().child_of(child).set<DirectionalLight>({})) {}

	[[nodiscard]] size_t DrawnIn(const ExtractionWorld& w) const {
		return w.DrawsOf(parent).size() + w.DrawsOf(child).size() + w.DrawsOf(grandchild).size();
	}
};

TEST(RenderExtraction, AHiddenParentsSubtreeAndLightsLeaveTheFrameUntilUnhidden) {
	ExtractionWorld w;
	const Family family(w);
	const auto bystander = w.Cube();
	w.Step();
	ASSERT_EQ(family.DrawnIn(w), 3U);
	ASSERT_EQ(w.Frame().lights.size(), 2U);

	family.parent.add<Hidden>();
	w.Step();

	EXPECT_EQ(family.DrawnIn(w), 0U);
	EXPECT_TRUE(w.Frame().lights.empty());
	EXPECT_EQ(w.DrawsOf(bystander).size(), 1U);

	family.parent.remove<Hidden>();
	w.Step();

	EXPECT_EQ(family.DrawnIn(w), 3U);
	EXPECT_EQ(w.Frame().lights.size(), 2U);
}

TEST(RenderExtraction, AHiddenChildLeavesItsParentDrawn) {
	ExtractionWorld w;
	const Family family(w);

	family.child.add<Hidden>();
	w.Step();

	EXPECT_EQ(w.DrawsOf(family.parent).size(), 1U);
	EXPECT_TRUE(w.DrawsOf(family.child).empty());
	EXPECT_TRUE(w.DrawsOf(family.grandchild).empty());
	ASSERT_EQ(w.Frame().lights.size(), 1U); // the sun under the child is gone, the lamp under the parent stays
	EXPECT_EQ(w.Frame().lights[0].id, family.lamp.id());
}

TEST(RenderExtraction, AHiddenModelAndAHiddenEmittersParticlesLeaveTheFrame) {
	ExtractionWorld w;
	const std::string path = test_support::WritePartsGlb("hidden_parts.glb", 2).string();
	const auto model =
		w.World().entity().set<Transform>({}).set<Material>({}).add<UseMesh>(engine::assets::LoadMesh(w.World(), path));
	const auto emitter = w.World().entity().set<Transform>({});
	const auto particle =
		w.World().entity().child_of(emitter).set<Transform>({}).set<SpherePrimitive>({}).set<Material>({});

	model.add<Hidden>();
	emitter.add<Hidden>();
	w.Step();

	EXPECT_TRUE(w.DrawsOf(model).empty());
	EXPECT_TRUE(w.DrawsOf(particle).empty());
}

TEST(RenderExtraction, ADisabledParentsChildrenAreStillDrawn) {
	ExtractionWorld w;
	const auto parent = w.Cube();
	const auto child = w.Cube().child_of(parent);

	parent.disable();
	w.Step();

	EXPECT_EQ(w.DrawsOf(child).size(), 1U);
}

TEST(RenderExtraction, HiddenLoadsFromLevelJson) {
	ExtractionWorld w;
	engine::level::LoadLevelFromSource(w.World(), R"({"entities": [
		{"name": "Shown", "components": {"transform": {}, "cube": {}, "material": {}}},
		{"name": "Ghost", "components": {"transform": {}, "cube": {}, "material": {}, "hidden": {}}}
	]})");
	w.Step();

	const auto shown = w.World().lookup("Shown");
	const auto ghost = w.World().lookup("Ghost");
	ASSERT_TRUE(shown.is_valid());
	ASSERT_TRUE(ghost.is_valid());
	EXPECT_TRUE(ghost.has<Hidden>());
	EXPECT_EQ(w.DrawsOf(shown).size(), 1U);
	EXPECT_TRUE(w.DrawsOf(ghost).empty());
}

// `cube` with a script child running SetHidden(self, `hidden`) each Tick, for a few Frames.
void RunSetHidden(ExtractionWorld& w, const flecs::entity cube, const bool hidden) {
	const std::string source =
		std::string{"void Tick(Entity self, float dt) { SetHidden(self, "} + (hidden ? "true" : "false") + "); }";
	const auto script =
		w.World().entity().child_of(cube).set<engine::scripting::ScriptComponent>({.inline_source = source});
	w.Step(3);
	script.destruct();
}

TEST(RenderExtraction, SetHiddenFromAScriptHidesAndShows) {
	ExtractionWorld w;
	const auto cube = w.Cube();

	RunSetHidden(w, cube, true);
	EXPECT_TRUE(cube.has<Hidden>());
	w.Step();
	EXPECT_TRUE(w.DrawsOf(cube).empty());

	RunSetHidden(w, cube, false);
	EXPECT_FALSE(cube.has<Hidden>());
	w.Step();
	EXPECT_EQ(w.DrawsOf(cube).size(), 1U);
}

} // namespace
