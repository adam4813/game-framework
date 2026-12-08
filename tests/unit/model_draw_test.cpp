// The drawing side of mesh, animation-set and shader Assets: until the Renderer exists, the render module loads each
// Asset through the platform once (models and clips by path, shaders from their stage files), draws with the handle
// the UseMesh / UseAnimationSet / UseShader target maps to, and frees it when the Asset is gone.

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::animation::UseAnimationSet;
using engine::platform::BatchStats;
using engine::platform::DrawMaterial;
using engine::platform::RenderCommand;
using engine::platform::ShaderStage;
using engine::platform::SkeletalPose;
using engine::render::Material;
using engine::render::RenderWith;
using engine::render::UseMesh;
using engine::render::UseShader;

namespace {

constexpr int kModel = 10;
constexpr int kClips = 20;
constexpr int kShader = 30;

// One skinned draw the platform saw.
struct SkinnedDraw {
	int mesh{-1};
	int set{-1};
	int clip{-1};
};

// Hands out one handle per kind, and records every load, unload and draw.
class ModelPlatform : public engine::platform::HeadlessPlatform {
public:
	std::vector<std::string> loadedModels;
	std::vector<int> unloadedModels;
	std::vector<std::string> loadedClipSets;
	std::vector<std::vector<ShaderStage>> loadedShaders;
	std::vector<int> unloadedShaders;
	std::vector<int> drawnModels;
	std::vector<int> drawnShaders;
	std::vector<SkinnedDraw> skinned;

	int LoadMesh(const std::string_view path) override {
		loadedModels.emplace_back(path);
		return kModel;
	}
	void UnloadMesh(const int handle) override { unloadedModels.push_back(handle); }
	int LoadSkeletalAnimationSet(const std::string_view path) override {
		loadedClipSets.emplace_back(path);
		return kClips;
	}
	int LoadShader(const std::vector<ShaderStage>& stages) override {
		loadedShaders.push_back(stages);
		return kShader;
	}
	void UnloadShader(const int handle) override { unloadedShaders.push_back(handle); }
	std::string ShaderDirectory() const override { return "shaders"; }
	BatchStats SubmitBatch(const std::span<const RenderCommand> commands) override {
		for (const auto& c : commands) {
			drawnModels.push_back(c.model);
			drawnShaders.push_back(c.material.shader);
		}
		return {};
	}
	void DrawMesh(const int handle, const glm::mat4&, const DrawMaterial& m) override {
		drawnModels.push_back(handle);
		drawnShaders.push_back(m.shader);
	}
	void DrawSkinnedMesh(
		const int mesh,
		const int set,
		const SkeletalPose& pose,
		const glm::mat4&,
		const DrawMaterial&
	) override {
		skinned.push_back({.mesh = mesh, .set = set, .clip = pose.clip});
	}
};

// A world on the ModelPlatform with a camera at z = 10 looking down -Z. Frame() runs the render systems by hand in
// their registration order.
struct ModelDrawWorld {
	std::unique_ptr<engine::EngineContext> ctx;
	ModelPlatform* platform{nullptr};

	ModelDrawWorld() {
		auto recording = std::make_unique<ModelPlatform>();
		platform = recording.get();
		ctx = std::make_unique<engine::EngineContext>(std::move(recording));
		World()
			.entity("Camera")
			.set<engine::spatial::Transform>({.position = {0, 0, 10}})
			.set<engine::render::Camera>({});
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	flecs::entity Model(const std::string& path) const {
		return World().entity().set<engine::spatial::Transform>({}).set<Material>({}).add<UseMesh>(
			engine::assets::LoadMesh(World(), path)
		);
	}

	void Frame() const {
		for (const auto* name :
			 {"SyncMeshCache",
			  "SyncAnimationSetCache",
			  "SyncShaderCache",
			  "Render3DBegin",
			  "RenderCubes",
			  "RenderMeshes",
			  "RenderSkinnedMeshes",
			  "Render3DFlush",
			  "Render3DEnd"}) {
			test_support::RunSystem(World(), name);
		}
	}
};

TEST(ModelDraw, AModelLoadsOnceByItsPathAndDraws) {
	const ModelDrawWorld w;
	w.Model("models/robot.glb");
	w.Model("models/robot.glb");

	w.Frame();
	w.Frame();

	EXPECT_EQ(w.platform->loadedModels, std::vector<std::string>{"models/robot.glb"});
	EXPECT_EQ(w.platform->drawnModels, (std::vector{kModel, kModel, kModel, kModel}));
}

TEST(ModelDraw, TheModelIsFreedWhenItsLastUserGoes) {
	const ModelDrawWorld w;
	const auto e = w.Model("models/robot.glb");
	w.Frame();

	e.destruct();
	w.Frame();

	EXPECT_EQ(w.platform->unloadedModels, std::vector{kModel});
}

TEST(ModelDraw, AnInstanceOfAModelPrefabDrawsItsModel) {
	const ModelDrawWorld w;
	const auto prefab =
		w.World().prefab().set<Material>({}).add<UseMesh>(engine::assets::LoadMesh(w.World(), "models/robot.glb"));
	w.World().entity().is_a(prefab).set<engine::spatial::Transform>({});

	w.Frame();

	EXPECT_EQ(w.platform->drawnModels, std::vector{kModel});
}

TEST(ModelDraw, AModelWithAnAnimationSetDrawsSkinnedAtItsPlayersClip) {
	const ModelDrawWorld w;
	w.Model("models/robot.glb")
		.add<UseAnimationSet>(engine::assets::LoadAnimationSet(w.World(), "models/robot.glb"))
		.set<engine::animation::AnimationPlayer>({.clip_index = 2});

	w.Frame();

	EXPECT_EQ(w.platform->loadedClipSets, std::vector<std::string>{"models/robot.glb"});
	ASSERT_EQ(w.platform->skinned.size(), 1U);
	EXPECT_EQ(w.platform->skinned[0].mesh, kModel);
	EXPECT_EQ(w.platform->skinned[0].set, kClips);
	EXPECT_EQ(w.platform->skinned[0].clip, 2);
	EXPECT_TRUE(w.platform->drawnModels.empty()); // not drawn a second time unskinned
}

TEST(ModelDraw, AMaterialsShaderIsCompiledFromTheShaderDirectoryAndDrawnWith) {
	const ModelDrawWorld w;
	const auto material = w.World().entity().set<Material>({}).add<UseShader>(
		engine::assets::LoadShader(w.World(), {{.type = "fragment", .path = "cutout.fs"}})
	);
	w.World().entity().set<engine::spatial::Transform>({}).set<engine::render::CubePrimitive>({}).add<RenderWith>(
		material
	);

	w.Frame();

	ASSERT_EQ(w.platform->loadedShaders.size(), 1U);
	EXPECT_EQ(w.platform->loadedShaders[0][0].path, "shaders/cutout.fs");
	EXPECT_EQ(w.platform->drawnShaders, std::vector{kShader});

	material.remove<UseShader>(flecs::Wildcard);
	w.Frame();
	EXPECT_EQ(w.platform->unloadedShaders, std::vector{kShader});
}

} // namespace
