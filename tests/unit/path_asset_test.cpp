#include <memory>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::render::MeshPrimitive;

namespace {

constexpr int kFileMeshHandle = 3;
constexpr int kUploadedMeshHandle = 7;

// Loads every mesh path as kFileMeshHandle and records each unload, so a test can see what the asset registry loaded
// and freed.
class MeshPlatform final : public engine::platform::HeadlessPlatform {
public:
	int LoadMesh(std::string_view) override { return kFileMeshHandle; }
	void UnloadMesh(const int handle) override { unloaded->push_back(handle); }

	std::shared_ptr<std::vector<int>> unloaded = std::make_shared<std::vector<int>>();
};

// Fails every mesh load and loads every sound as kFileMeshHandle, counting the calls.
class CountingPlatform final : public engine::platform::HeadlessPlatform {
public:
	int LoadMesh(std::string_view) override {
		++*meshLoads;
		return -1;
	}
	int LoadSound(std::string_view) override {
		++*soundLoads;
		return kFileMeshHandle;
	}

	std::shared_ptr<int> meshLoads = std::make_shared<int>(0);
	std::shared_ptr<int> soundLoads = std::make_shared<int>(0);
};

struct AssetWorld {
	std::shared_ptr<std::vector<int>> unloaded;
	std::unique_ptr<engine::EngineContext> ctx;

	AssetWorld() {
		auto platform = std::make_unique<MeshPlatform>();
		unloaded = platform->unloaded;
		ctx = std::make_unique<engine::EngineContext>(std::move(platform));
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
};

TEST(PathAsset, AMeshPrimitiveWithNoPathKeepsTheHandleItWasGiven) {
	const AssetWorld w;
	const auto e = w.World().entity().set<MeshPrimitive>({.path = "", .handle = kUploadedMeshHandle});

	EXPECT_EQ(e.get<MeshPrimitive>().handle, kUploadedMeshHandle);
}

TEST(PathAsset, AMeshPrimitiveWithAPathLoadsThatMesh) {
	const AssetWorld w;
	const auto e = w.World().entity().set<MeshPrimitive>({.path = "models/cube.glb"});

	EXPECT_EQ(e.get<MeshPrimitive>().handle, kFileMeshHandle);
}

TEST(PathAsset, RemovingAMeshPrimitiveWithNoPathLeavesItsMeshLoaded) {
	const AssetWorld w;
	const auto owner = w.World().entity().set<MeshPrimitive>({.path = "models/cube.glb"});
	const auto borrower = w.World().entity().set<MeshPrimitive>({.path = "", .handle = kFileMeshHandle});

	borrower.remove<MeshPrimitive>();
	EXPECT_TRUE(w.unloaded->empty());

	owner.remove<MeshPrimitive>();
	EXPECT_EQ(*w.unloaded, std::vector{kFileMeshHandle});
}

TEST(PathAsset, RemovingTheLastMeshPrimitiveWithAPathUnloadsItsMesh) {
	const AssetWorld w;
	const auto e = w.World().entity().set<MeshPrimitive>({.path = "models/cube.glb"});

	e.remove<MeshPrimitive>();

	EXPECT_EQ(*w.unloaded, std::vector{kFileMeshHandle});
}

TEST(AssetCache, AFailedPathIsLoadedOnceAndEveryAcquireReturnsMinusOne) {
	auto platform = std::make_unique<CountingPlatform>();
	const auto meshLoads = platform->meshLoads;
	const engine::EngineContext ctx{std::move(platform)};
	const flecs::world& world = *ctx.GetWorld();

	for (int i = 0; i < 5; ++i) {
		EXPECT_EQ(engine::assets::LoadMesh(world, "models/missing.glb"), -1);
	}

	EXPECT_EQ(*meshLoads, 1);
}

TEST(AssetCache, ClearingFailedAssetsAllowsARetry) {
	auto platform = std::make_unique<CountingPlatform>();
	const auto meshLoads = platform->meshLoads;
	const engine::EngineContext ctx{std::move(platform)};
	const flecs::world& world = *ctx.GetWorld();

	engine::assets::LoadMesh(world, "models/missing.glb");
	engine::assets::ClearFailedAssets(world);
	engine::assets::LoadMesh(world, "models/missing.glb");

	EXPECT_EQ(*meshLoads, 2);
}

TEST(AssetCache, ALoadedPathIsLoadedOnceAndReferenceCounted) {
	auto platform = std::make_unique<CountingPlatform>();
	const auto soundLoads = platform->soundLoads;
	const engine::EngineContext ctx{std::move(platform)};
	const flecs::world& world = *ctx.GetWorld();
	using engine::assets::AssetType;

	EXPECT_EQ(engine::assets::LoadSound(world, "a.wav"), kFileMeshHandle);
	EXPECT_EQ(engine::assets::LoadSound(world, "a.wav"), kFileMeshHandle);
	EXPECT_EQ(engine::assets::Get(world, AssetType::Sound, "a.wav"), kFileMeshHandle);
	EXPECT_EQ(*soundLoads, 1);

	engine::assets::Release(world, AssetType::Sound, "a.wav");
	EXPECT_EQ(engine::assets::Get(world, AssetType::Sound, "a.wav"), kFileMeshHandle);
	engine::assets::Release(world, AssetType::Sound, "a.wav");
	EXPECT_EQ(engine::assets::Get(world, AssetType::Sound, "a.wav"), -1);
}

} // namespace
