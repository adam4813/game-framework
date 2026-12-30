// Mesh and animation-set Assets (ADR 0012): a model file becomes a mesh Asset holding its local bounds, and its clips
// an animation-set Asset holding their names and durations.
// Each is shared through its Asset Role pair and destroyed when the last pair goes, like a texture.

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "gltf_writer.hpp"
#include "png_bytes.hpp"

using engine::animation::UseAnimationSet;
using engine::assets::Albedo;
using engine::assets::AnimationClips;
using engine::assets::AssetPath;
using engine::assets::ImageData;
using engine::assets::LoadAnimationSet;
using engine::assets::LoadMesh;
using engine::assets::Material;
using engine::assets::MeshAsset;
using engine::assets::MeshBounds;
using engine::assets::MeshParts;
using engine::assets::NormalMap;
using engine::assets::PartMaterial;
using engine::render::UseMesh;

namespace {

struct ModelWorld : test_support::EngineWorld {
	std::string path =
		test_support::WriteQuadGlb("walker.glb", {{.name = "Walk", .end = 1.5F}, {.name = "Idle", .end = 0.5F}})
			.string();
};

TEST(MeshAsset, AHeadlessWorldKnowsAModelsRealLocalBounds) {
	const ModelWorld w;
	const auto& bounds = LoadMesh(w.World(), w.path).get<MeshBounds>();

	// The quad spans (0, 0, 0)-(1, 1, 0) on a node moved 10 along x.
	EXPECT_FLOAT_EQ(bounds.min.x, 10.0F);
	EXPECT_FLOAT_EQ(bounds.max.x, 11.0F);
	EXPECT_FLOAT_EQ(bounds.min.y, 0.0F);
	EXPECT_FLOAT_EQ(bounds.max.y, 1.0F);
	EXPECT_FLOAT_EQ(bounds.max.z, 0.0F);
	EXPECT_FALSE(bounds.Empty());
}

TEST(MeshAsset, AMissingModelIsStillOneAssetForItsPathWithEmptyBounds) {
	const ModelWorld w;
	const flecs::entity mesh = LoadMesh(w.World(), "missing/nothing.glb");

	EXPECT_TRUE(mesh.get<MeshBounds>().Empty());
	EXPECT_EQ(LoadMesh(w.World(), "missing/nothing.glb"), mesh);
}

TEST(MeshAsset, TwoUsersShareOneMeshDestroyedWhenTheLastPairGoes) {
	ModelWorld w;
	const auto a = w.World().entity().add<UseMesh>(LoadMesh(w.World(), w.path));
	const auto b = w.World().entity().add<UseMesh>(LoadMesh(w.World(), w.path));
	const flecs::entity mesh = a.target<UseMesh>();
	EXPECT_EQ(b.target<UseMesh>(), mesh);
	EXPECT_EQ(mesh.get<AssetPath>().path, w.path);

	a.destruct();
	w.Step();
	EXPECT_TRUE(mesh.is_alive());
	b.remove<UseMesh>(mesh);
	w.Step();
	EXPECT_FALSE(mesh.is_alive());
}

TEST(MeshAsset, APrefabsMeshIsInheritedByItsInstances) {
	const ModelWorld w;
	const auto prefab = w.World().prefab().add<UseMesh>(LoadMesh(w.World(), w.path));
	const auto instance = w.World().entity().is_a(prefab);

	EXPECT_EQ(instance.target<UseMesh>(), prefab.target<UseMesh>());
}

// A prefab's own pair is a user of its Asset, so the mesh outlives an entity that shared it for a while.
TEST(MeshAsset, APrefabKeepsItsMeshWhenAnotherUserGoes) {
	ModelWorld w;
	const auto prefab = w.World().prefab().add<UseMesh>(LoadMesh(w.World(), w.path));
	const auto instance = w.World().entity().is_a(prefab);
	const flecs::entity mesh = prefab.target<UseMesh>();

	w.World().entity().add<UseMesh>(mesh).destruct();
	w.Step();

	ASSERT_TRUE(mesh.is_alive());
	EXPECT_EQ(instance.target<UseMesh>(), mesh);

	instance.destruct();
	prefab.destruct();
	w.Step();
	EXPECT_FALSE(mesh.is_alive());
}

// A model whose two primitives use materials "Bark" (an external image as albedo, an embedded one as normal map) and an
// unnamed one, and an external image file beside it.
struct MaterialModelWorld : test_support::EngineWorld {
	std::filesystem::path file;
	std::string path;
	std::string external;

	MaterialModelWorld() {
		// Its own name, so test processes running at once don't write one file.
		const std::string image = "bark_" + std::to_string(std::random_device{}()) + ".png";
		test_support::GlbBuilder glb;
		const int positions = glb.Floats({0, 0, 0, 1, 0, 0, 1, 1, 0}, "VEC3");
		const int embedded = glb.View(test_support::PngBytes(2, 1, std::vector<uint8_t>(8, 255)));
		file = glb.Write(
			"materials.glb",
			R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[)"
			R"({"attributes":{"POSITION":)"
				+ std::to_string(positions)
				+ R"(},"material":0},)"
				  R"({"attributes":{"POSITION":)"
				+ std::to_string(positions)
				+ R"(},"material":1}]}],)"
				  R"("images":[{"uri":")"
				+ image
				+ R"("},{"bufferView":)"
				+ std::to_string(embedded)
				+ R"(,"mimeType":"image/png"}],)"
				  R"("textures":[{"source":0},{"source":1}],)"
				  R"("materials":[{"name":"Bark","pbrMetallicRoughness":{"baseColorFactor":[1,0,0.5,1],)"
				  R"("metallicFactor":0.25,"roughnessFactor":0.5,"baseColorTexture":{"index":0}},)"
				  R"("normalTexture":{"index":1,"scale":0.5},"occlusionTexture":{"index":1,"strength":0.25},"emissiveFactor":[0.5,0,0],)"
				  R"("extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":4}},"doubleSided":true},{}])"
		);
		path = file.string();
		external = (file.parent_path() / image).string();
		std::ofstream(external, std::ios::binary) << test_support::PngBytes(1, 1, {0, 255, 0, 255});
	}
};

// A server or a tool loads the same model data as the game: a model's materials don't need the render module.
TEST(MeshAsset, AWorldWithOnlyTheAssetModuleGetsTheMaterials) {
	const MaterialModelWorld files;
	flecs::world world;
	world.import<engine::assets::AssetsModule>();

	const auto& parts = LoadMesh(world, files.path).get<MeshParts>().parts;
	ASSERT_EQ(parts.size(), 2U);
	const flecs::entity bark = world.entity(parts[0].material);
	ASSERT_TRUE(bark.is_valid());
	EXPECT_FLOAT_EQ(bark.get<Material>().metallic, 0.25F);
	EXPECT_EQ(bark.target<Albedo>().get<AssetPath>().path, files.external);
}

TEST(MeshAsset, EachMaterialIsAnAssetAtTheFilesMaterialPathHeldByTheMesh) {
	const MaterialModelWorld w;
	const flecs::entity mesh = LoadMesh(w.World(), w.path);

	const auto& parts = mesh.get<MeshParts>().parts;
	ASSERT_EQ(parts.size(), 2U);
	const flecs::entity bark = w.World().entity(parts[0].material);
	const flecs::entity unnamed = w.World().entity(parts[1].material);
	EXPECT_EQ(bark.get<AssetPath>().path, w.path + "#material/Bark");
	EXPECT_EQ(unnamed.get<AssetPath>().path, w.path + "#material/1");
	EXPECT_TRUE(mesh.has<PartMaterial>(bark));
	EXPECT_TRUE(mesh.has<PartMaterial>(unnamed));

	// The glTF factors become the material's fields.
	EXPECT_EQ(bark.get<Material>().color.r, 255);
	EXPECT_EQ(bark.get<Material>().color.g, 0);
	EXPECT_EQ(bark.get<Material>().color.b, 188) << "half the light, sRGB-encoded";
	EXPECT_TRUE(bark.get<Material>().double_sided);
	EXPECT_FLOAT_EQ(bark.get<Material>().metallic, 0.25F);
	EXPECT_FLOAT_EQ(bark.get<Material>().roughness, 0.5F);
	EXPECT_FLOAT_EQ(bark.get<Material>().normal_scale, 0.5F);
	EXPECT_FLOAT_EQ(bark.get<Material>().occlusion_strength, 0.25F);
	EXPECT_EQ(bark.get<Material>().emissive.r, 188) << "half the light, sRGB-encoded";
	EXPECT_EQ(bark.get<Material>().emissive.g, 0);
	EXPECT_FLOAT_EQ(bark.get<Material>().emissive_strength, 4.0F);
	// glTF's defaults, not Material's.
	EXPECT_FALSE(unnamed.get<Material>().double_sided);
	EXPECT_FLOAT_EQ(unnamed.get<Material>().metallic, 1.0F);
	EXPECT_FLOAT_EQ(unnamed.get<Material>().roughness, 1.0F);
	EXPECT_FLOAT_EQ(unnamed.get<Material>().normal_scale, 1.0F);
	EXPECT_FLOAT_EQ(unnamed.get<Material>().occlusion_strength, 1.0F);
}

TEST(MeshAsset, AnEmbeddedImageIsATextureAtTheFilesImagePath) {
	const MaterialModelWorld w;
	const flecs::entity bark = w.World().entity(LoadMesh(w.World(), w.path).get<MeshParts>().parts[0].material);

	const flecs::entity normal = bark.target<NormalMap>();
	EXPECT_EQ(normal.get<AssetPath>().path, w.path + "#image/1");
	EXPECT_EQ(normal.get<ImageData>().width, 2);
	EXPECT_EQ(normal.get<ImageData>().height, 1);
}

TEST(MeshAsset, AnExternalImageIsTheSameTextureAsLoadingItsFile) {
	const MaterialModelWorld w;
	const flecs::entity bark = w.World().entity(LoadMesh(w.World(), w.path).get<MeshParts>().parts[0].material);

	const flecs::entity albedo = bark.target<Albedo>();
	EXPECT_EQ(albedo, engine::assets::LoadTexture(w.World(), w.external));
	EXPECT_EQ(albedo.get<ImageData>().rgba, (std::vector<uint8_t>{0, 255, 0, 255}));
}

// glTF gives a metallic-roughness image's red channel no meaning unless the material names it as its occlusion too.
TEST(MeshAsset, AnOrmMapHoldsOcclusionOnlyWhenItIsTheFilesOcclusionMap) {
	test_support::GlbBuilder glb;
	const std::string positions = std::to_string(glb.Floats({0, 0, 0, 1, 0, 0, 1, 1, 0}, "VEC3"));
	const std::string image = std::to_string(glb.View(test_support::PngBytes(1, 1, {10, 20, 30, 255})));
	const std::string primitive = R"({"attributes":{"POSITION":)" + positions + R"(},"material":)";
	const auto file = glb.Write(
		"orm.glb",
		R"("nodes":[{"mesh":0}],"meshes":[{"primitives":[)"
			+ primitive
			+ "0},"
			+ primitive
			+ "1},"
			+ primitive
			+ R"(2}]}],"images":[{"bufferView":)"
			+ image
			+ R"(,"mimeType":"image/png"},{"bufferView":)"
			+ image
			+ R"(,"mimeType":"image/png"}],"textures":[{"source":0},{"source":1}],"materials":[)"
			  R"({"pbrMetallicRoughness":{"metallicRoughnessTexture":{"index":0}},"occlusionTexture":{"index":0}},)"
			  R"({"pbrMetallicRoughness":{"metallicRoughnessTexture":{"index":0}},"occlusionTexture":{"index":1}},)"
			  R"({"pbrMetallicRoughness":{"metallicRoughnessTexture":{"index":0}}}])"
	);
	const test_support::EngineWorld w;
	const auto& parts = LoadMesh(w.World(), file.string()).get<MeshParts>().parts;
	const auto texel_of = [&](const size_t part) {
		return w.World().entity(parts.at(part).material).target<engine::assets::OrmMap>().get<ImageData>().rgba;
	};

	EXPECT_EQ(texel_of(0), (std::vector<uint8_t>{10, 20, 30, 255}));
	EXPECT_EQ(texel_of(1), (std::vector<uint8_t>{255, 20, 30, 255})) << "a separate occlusion map";
	EXPECT_EQ(texel_of(2), (std::vector<uint8_t>{255, 20, 30, 255})) << "no occlusion map";
}

TEST(MeshAsset, AMeshsMaterialsAndImagesGoWhenItsLastUserDoes) {
	MaterialModelWorld w;
	const auto user = w.World().entity().add<UseMesh>(LoadMesh(w.World(), w.path));
	const flecs::entity mesh = user.target<UseMesh>();
	const flecs::entity bark = w.World().entity(mesh.get<MeshParts>().parts[0].material);
	const flecs::entity normal = bark.target<NormalMap>();

	user.destruct();
	w.Step(4); // the mesh, then its materials, then their images, a Frame apart
	EXPECT_FALSE(mesh.is_alive());
	EXPECT_FALSE(bark.is_alive());
	EXPECT_FALSE(normal.is_alive());
}

TEST(MeshAsset, AnUnreadableModelLogsWhyAndHasNoMeshData) {
	const ModelWorld w;
	const flecs::entity mesh = LoadMesh(w.World(), "missing/nothing.glb");

	EXPECT_FALSE(mesh.has<MeshAsset>());
	EXPECT_TRUE(mesh.get<MeshParts>().parts.empty());
}

TEST(MeshAsset, SandboxsRobotIsOneMeshAssetWithThreeMaterialAssets) {
	const ModelWorld w;
	const std::string robot = std::string{SANDBOX_MODELS_DIR} + "/robot.glb";
	const flecs::entity mesh = LoadMesh(w.World(), robot);

	EXPECT_EQ(mesh.get<MeshParts>().parts.size(), 19U);
	EXPECT_EQ(mesh.get<MeshAsset>().skin->joint_names.size(), 43U);
	std::vector<std::string> materials;
	mesh.each<PartMaterial>([&](const flecs::entity material) { materials.push_back(material.get<AssetPath>().path); });
	std::ranges::sort(materials);
	EXPECT_EQ(
		materials,
		(std::vector<std::string>{robot + "#material/Black", robot + "#material/Grey", robot + "#material/Main"})
	);
	EXPECT_EQ(LoadAnimationSet(w.World(), robot).get<AnimationClips>().clips.size(), 14U);
}

TEST(AnimationSetAsset, AHeadlessWorldKnowsEachClipsNameAndDuration) {
	const ModelWorld w;
	const auto& clips = LoadAnimationSet(w.World(), w.path).get<AnimationClips>().clips;

	ASSERT_EQ(clips.size(), 2U);
	EXPECT_EQ(clips[0].name, "Walk");
	EXPECT_FLOAT_EQ(clips[0].duration, 1.5F);
	EXPECT_EQ(clips[1].name, "Idle");
	EXPECT_FLOAT_EQ(clips[1].duration, 0.5F);
}

TEST(AnimationSetAsset, AMeshAndAnAnimationSetOfOneFileAreTwoAssets) {
	ModelWorld w;
	const auto e = w.World()
					   .entity()
					   .add<UseMesh>(LoadMesh(w.World(), w.path))
					   .add<UseAnimationSet>(LoadAnimationSet(w.World(), w.path));

	EXPECT_NE(e.target<UseMesh>(), e.target<UseAnimationSet>());
	EXPECT_TRUE(e.target<UseAnimationSet>().has<AnimationClips>());

	e.destruct();
	w.Step();
	EXPECT_EQ(w.World().count<MeshBounds>(), 0);
	EXPECT_EQ(w.World().count<AnimationClips>(), 0);
}

TEST(AnimationSetAsset, APlayerBindsItsClipFromTheAssetsMetadata) {
	const ModelWorld w;
	const auto e = w.World()
					   .entity()
					   .add<UseAnimationSet>(LoadAnimationSet(w.World(), w.path))
					   .set<engine::animation::AnimationPlayer>({.clip = "Idle"});

	test_support::RunSystem(w.World(), "BindSkeletalClips");

	const auto& player = e.get<engine::animation::AnimationPlayer>();
	EXPECT_EQ(player.clip_index, 1);
	EXPECT_FLOAT_EQ(player.clip_duration, 0.5F);
}

TEST(AnimationSetAsset, AnUnknownClipNamePlaysTheFirstClip) {
	const ModelWorld w;
	const auto e = w.World()
					   .entity()
					   .add<UseAnimationSet>(LoadAnimationSet(w.World(), w.path))
					   .set<engine::animation::AnimationPlayer>({.clip = "Run"});

	test_support::RunSystem(w.World(), "BindSkeletalClips");

	const auto& player = e.get<engine::animation::AnimationPlayer>();
	EXPECT_EQ(player.clip_index, 0);
	EXPECT_FLOAT_EQ(player.clip_duration, 1.5F);
}

// Where a test script writes the paths it read.
struct PathProbe {
	std::string mesh{"unset"};
	std::string animation_set{"unset"};
};

// A "Model" entity running a script with `source` for a few Frames.
struct ScriptWorld : ModelWorld {
	flecs::entity model;

	explicit ScriptWorld(const std::string& source) {
		flecs::world& world = World();
		world.component<PathProbe>().member<std::string>("mesh").member<std::string>("animation_set");
		engine::scripting::RegisterComponentForScripts(world, world.component<PathProbe>());
		model = world.entity("Model").set<PathProbe>({});
		world.entity().child_of(model).set<engine::scripting::ScriptComponent>({.inline_source = source});
		Step(3);
	}
};

TEST(ModelScript, SetMeshAndSetAnimationSetPointTheEntityAtTheAssets) {
	const std::string path = test_support::WriteQuadGlb("scripted.glb", {{.name = "Wave"}}).generic_string();
	const ScriptWorld w(
		"void Tick(Entity self, float dt) { self.SetMesh('" + path + "'); self.SetAnimationSet('" + path + "'); }"
	);

	EXPECT_EQ(w.model.target<UseMesh>().get<AssetPath>().path, path);
	EXPECT_EQ(w.model.target<UseAnimationSet>().get<AnimationClips>().clips.at(0).name, "Wave");
}

TEST(ModelScript, GetMeshAndGetAnimationSetReadThePaths) {
	const std::string path = test_support::WriteQuadGlb("scripted.glb").generic_string();
	const ScriptWorld w(
		R"(
		void Tick(Entity self, float dt) {
			if (self.GetMesh() == "") { self.SetMesh(')"
		+ path
		+ R"('); }
			self.GetPathProbe().mesh = self.GetMesh();
			self.GetPathProbe().animation_set = self.GetAnimationSet();
		}
	)"
	);

	EXPECT_EQ(w.model.get<PathProbe>().mesh, path);
	EXPECT_EQ(w.model.get<PathProbe>().animation_set, "");
}

TEST(ModelScript, SetMeshWithAnEmptyPathRemovesTheMesh) {
	const std::string path = test_support::WriteQuadGlb("scripted.glb").generic_string();
	ScriptWorld w(R"(void Tick(Entity self, float dt) { self.SetMesh(""); })");
	// The script ran before the pair below existed, so set it and run one more Frame.
	w.model.add<UseMesh>(LoadMesh(w.World(), path));

	w.Step();
	EXPECT_FALSE(w.model.has<UseMesh>(flecs::Wildcard));
	EXPECT_EQ(w.World().count<MeshBounds>(), 1); // the Frame drawn after this Step still points at the Mesh

	w.Step();
	EXPECT_EQ(w.World().count<MeshBounds>(), 0); // gone at the start of the next Step
}

} // namespace
