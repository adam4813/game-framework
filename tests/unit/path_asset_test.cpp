// Int-handle path assets (sounds and music): a component with a `path` and a `handle`, whose handle the asset
// registry loads by path, deduplicates and reference-counts, and frees with the last component naming the path.

#include <memory>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::audio::SoundEffect;

namespace {

constexpr int kFileSoundHandle = 3;
constexpr int kOwnedSoundHandle = 7;

// Loads every sound path as kFileSoundHandle and records each unload, so a test can see what the asset registry
// loaded and freed.
class SoundPlatform final : public engine::platform::HeadlessPlatform {
public:
	int LoadSound(std::string_view) override { return kFileSoundHandle; }
	void UnloadSound(const int handle) override { unloaded->push_back(handle); }

	std::shared_ptr<std::vector<int>> unloaded = std::make_shared<std::vector<int>>();
};

// Fails every sound load and loads every music file as kFileSoundHandle, counting the calls.
class CountingPlatform final : public engine::platform::HeadlessPlatform {
public:
	int LoadSound(std::string_view) override {
		++*soundLoads;
		return -1;
	}
	int LoadMusic(std::string_view) override {
		++*musicLoads;
		return kFileSoundHandle;
	}

	std::shared_ptr<int> soundLoads = std::make_shared<int>(0);
	std::shared_ptr<int> musicLoads = std::make_shared<int>(0);
};

struct AssetWorld {
	std::shared_ptr<std::vector<int>> unloaded;
	std::unique_ptr<engine::EngineContext> ctx;

	AssetWorld() {
		auto platform = std::make_unique<SoundPlatform>();
		unloaded = platform->unloaded;
		ctx = std::make_unique<engine::EngineContext>(std::move(platform));
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }
};

TEST(PathAsset, ASoundWithNoPathKeepsTheHandleItWasGiven) {
	const AssetWorld w;
	const auto e = w.World().entity().set<SoundEffect>({.path = "", .handle = kOwnedSoundHandle});

	EXPECT_EQ(e.get<SoundEffect>().handle, kOwnedSoundHandle);
}

TEST(PathAsset, ASoundWithAPathLoadsThatSound) {
	const AssetWorld w;
	const auto e = w.World().entity().set<SoundEffect>({.path = "audio/jump.wav"});

	EXPECT_EQ(e.get<SoundEffect>().handle, kFileSoundHandle);
}

TEST(PathAsset, RemovingASoundWithNoPathLeavesItsSoundLoaded) {
	const AssetWorld w;
	const auto owner = w.World().entity().set<SoundEffect>({.path = "audio/jump.wav"});
	const auto borrower = w.World().entity().set<SoundEffect>({.path = "", .handle = kFileSoundHandle});

	borrower.remove<SoundEffect>();
	EXPECT_TRUE(w.unloaded->empty());

	owner.remove<SoundEffect>();
	EXPECT_EQ(*w.unloaded, std::vector{kFileSoundHandle});
}

TEST(PathAsset, RemovingTheLastSoundWithAPathUnloadsIt) {
	const AssetWorld w;
	const auto e = w.World().entity().set<SoundEffect>({.path = "audio/jump.wav"});

	e.remove<SoundEffect>();

	EXPECT_EQ(*w.unloaded, std::vector{kFileSoundHandle});
}

TEST(AssetCache, AFailedPathIsLoadedOnceAndEveryAcquireReturnsMinusOne) {
	auto platform = std::make_unique<CountingPlatform>();
	const auto soundLoads = platform->soundLoads;
	const engine::EngineContext ctx{std::move(platform)};
	const flecs::world& world = *ctx.GetWorld();

	for (int i = 0; i < 5; ++i) {
		EXPECT_EQ(engine::assets::LoadSound(world, "audio/missing.wav"), -1);
	}

	EXPECT_EQ(*soundLoads, 1);
}

TEST(AssetCache, ClearingFailedAssetsAllowsARetry) {
	auto platform = std::make_unique<CountingPlatform>();
	const auto soundLoads = platform->soundLoads;
	const engine::EngineContext ctx{std::move(platform)};
	const flecs::world& world = *ctx.GetWorld();

	engine::assets::LoadSound(world, "audio/missing.wav");
	engine::assets::ClearFailedAssets(world);
	engine::assets::LoadSound(world, "audio/missing.wav");

	EXPECT_EQ(*soundLoads, 2);
}

TEST(AssetCache, ALoadedPathIsLoadedOnceAndReferenceCounted) {
	auto platform = std::make_unique<CountingPlatform>();
	const auto musicLoads = platform->musicLoads;
	const engine::EngineContext ctx{std::move(platform)};
	const flecs::world& world = *ctx.GetWorld();
	using engine::assets::AssetType;

	EXPECT_EQ(engine::assets::LoadMusic(world, "a.ogg"), kFileSoundHandle);
	EXPECT_EQ(engine::assets::LoadMusic(world, "a.ogg"), kFileSoundHandle);
	EXPECT_EQ(engine::assets::Get(world, AssetType::Music, "a.ogg"), kFileSoundHandle);
	EXPECT_EQ(*musicLoads, 1);

	engine::assets::Release(world, AssetType::Music, "a.ogg");
	EXPECT_EQ(engine::assets::Get(world, AssetType::Music, "a.ogg"), kFileSoundHandle);
	engine::assets::Release(world, AssetType::Music, "a.ogg");
	EXPECT_EQ(engine::assets::Get(world, AssetType::Music, "a.ogg"), -1);
}

TEST(AssetCache, AnAssetEntityKindIsNotAcquiredAsAHandle) {
	const AssetWorld w;
	EXPECT_EQ(engine::assets::Acquire(w.World(), engine::assets::AssetType::Mesh, "models/cube.glb"), -1);
}

} // namespace
