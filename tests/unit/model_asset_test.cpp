// Mesh, animation-set and shader Assets (ADR 0012): a model file becomes a mesh Asset holding its local bounds, its
// clips an animation-set Asset holding their names and durations, and a list of shader stage files a shader Asset.
// Each is shared through its Asset Role pair and destroyed when the last pair goes, like a texture.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "gltf_writer.hpp"

using engine::animation::UseAnimationSet;
using engine::assets::AnimationClips;
using engine::assets::AssetPath;
using engine::assets::LoadAnimationSet;
using engine::assets::LoadMesh;
using engine::assets::LoadShader;
using engine::assets::MeshBounds;
using engine::assets::ShaderSource;
using engine::render::UseMesh;
using engine::render::UseShader;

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
	const ModelWorld w;
	const auto a = w.World().entity().add<UseMesh>(LoadMesh(w.World(), w.path));
	const auto b = w.World().entity().add<UseMesh>(LoadMesh(w.World(), w.path));
	const flecs::entity mesh = a.target<UseMesh>();
	EXPECT_EQ(b.target<UseMesh>(), mesh);
	EXPECT_EQ(mesh.get<AssetPath>().path, w.path);

	a.destruct();
	EXPECT_TRUE(mesh.is_alive());
	b.remove<UseMesh>(mesh);
	EXPECT_FALSE(mesh.is_alive());
}

TEST(MeshAsset, APrefabsMeshIsInheritedByItsInstances) {
	const ModelWorld w;
	const auto prefab = w.World().prefab().add<UseMesh>(LoadMesh(w.World(), w.path));
	const auto instance = w.World().entity().is_a(prefab);

	EXPECT_EQ(instance.target<UseMesh>(), prefab.target<UseMesh>());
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
	const ModelWorld w;
	const auto e = w.World()
					   .entity()
					   .add<UseMesh>(LoadMesh(w.World(), w.path))
					   .add<UseAnimationSet>(LoadAnimationSet(w.World(), w.path));

	EXPECT_NE(e.target<UseMesh>(), e.target<UseAnimationSet>());
	EXPECT_TRUE(e.target<UseAnimationSet>().has<AnimationClips>());

	e.destruct();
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

TEST(ShaderAsset, OneStageListIsOneSharedAssetNamedByItsStages) {
	const ModelWorld w;
	const std::vector<engine::platform::ShaderStage> stages{
		{.type = "vertex", .path = "tilemap.vs"},
		{.type = "fragment", .path = "tilemap.fs"},
	};
	const auto a = w.World().entity().add<UseShader>(LoadShader(w.World(), stages));
	const auto b = w.World().entity().add<UseShader>(LoadShader(w.World(), stages));
	const flecs::entity shader = a.target<UseShader>();

	EXPECT_EQ(b.target<UseShader>(), shader);
	EXPECT_EQ(shader.get<AssetPath>().path, "vertex:tilemap.vs;fragment:tilemap.fs");
	EXPECT_EQ(shader.get<ShaderSource>().stages.size(), 2U);

	a.destruct();
	b.destruct();
	EXPECT_FALSE(shader.is_alive());
}

TEST(ShaderAsset, NoStagesIsNoAsset) {
	const ModelWorld w;
	EXPECT_FALSE(LoadShader(w.World(), {}));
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
		"void Tick(Entity self, float dt) { SetMesh(self, '" + path + "'); SetAnimationSet(self, '" + path + "'); }"
	);

	EXPECT_EQ(w.model.target<UseMesh>().get<AssetPath>().path, path);
	EXPECT_EQ(w.model.target<UseAnimationSet>().get<AnimationClips>().clips.at(0).name, "Wave");
}

TEST(ModelScript, GetMeshAndGetAnimationSetReadThePaths) {
	const std::string path = test_support::WriteQuadGlb("scripted.glb").generic_string();
	const ScriptWorld w(
		R"(
		void Tick(Entity self, float dt) {
			if (GetMesh(self) == "") { SetMesh(self, ')"
		+ path
		+ R"('); }
			self.GetPathProbe().mesh = GetMesh(self);
			self.GetPathProbe().animation_set = GetAnimationSet(self);
		}
	)"
	);

	EXPECT_EQ(w.model.get<PathProbe>().mesh, path);
	EXPECT_EQ(w.model.get<PathProbe>().animation_set, "");
}

TEST(ModelScript, SetMeshWithAnEmptyPathRemovesTheMesh) {
	const std::string path = test_support::WriteQuadGlb("scripted.glb").generic_string();
	ScriptWorld w(R"(void Tick(Entity self, float dt) { SetMesh(self, ""); })");
	// The script ran before the pair below existed, so set it and run one more Frame.
	w.model.add<UseMesh>(LoadMesh(w.World(), path));

	w.Step();

	EXPECT_FALSE(w.model.has<UseMesh>(flecs::Wildcard));
	EXPECT_EQ(w.World().count<MeshBounds>(), 0);
}

} // namespace
