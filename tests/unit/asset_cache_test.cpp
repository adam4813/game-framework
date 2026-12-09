#include <gtest/gtest.h>

#include <format>
#include <string>
#include <vector>

#include "engine/render/asset_cache.hpp"

// The Renderer's GPU cache diff (ADR 0012): each Frame's asset list against what the Renderer holds, with no GPU.
namespace {

using engine::assets::AssetType;
using engine::render::AssetCache;
using engine::render::FrameAsset;

// What a fake GPU did, in order: "upload 7@0" (Asset 7 at version 0), "update 7@1", "unload 7".
struct GpuLog {
	std::vector<std::string> calls;
	int next_handle{100};
};

// One Frame's Sync of textures, logging into `log`. The fake GPU's handle is the Asset id plus 100 per upload.
void SyncTextures(AssetCache<int>& cache, const std::vector<FrameAsset>& assets, GpuLog& log) {
	cache.Sync(
		assets,
		AssetType::Texture,
		[&log](const FrameAsset& a) {
			log.calls.push_back(std::format("upload {}@{}", a.id, a.version));
			return log.next_handle++;
		},
		[&log](const FrameAsset& a, int&) { log.calls.push_back(std::format("update {}@{}", a.id, a.version)); },
		[&log](const int& handle) { log.calls.push_back(std::format("unload {}", handle)); }
	);
}

FrameAsset Texture(const flecs::entity_t id, const uint32_t version = 0) {
	return {.id = id, .kind = AssetType::Texture, .version = version};
}

TEST(AssetCache, AnAssetIsUploadedOnceWhileItIsListed) {
	AssetCache<int> cache;
	GpuLog log;
	SyncTextures(cache, {Texture(7)}, log);
	SyncTextures(cache, {Texture(7)}, log);
	EXPECT_EQ(log.calls, std::vector<std::string>{"upload 7@0"});
	ASSERT_NE(cache.Find(7), nullptr);
	EXPECT_EQ(*cache.Find(7), 100);
}

TEST(AssetCache, AVersionBumpUpdatesTheCachedCopy) {
	AssetCache<int> cache;
	GpuLog log;
	SyncTextures(cache, {Texture(7)}, log);
	SyncTextures(cache, {Texture(7, 1)}, log);
	SyncTextures(cache, {Texture(7, 1)}, log);
	EXPECT_EQ(log.calls, (std::vector<std::string>{"upload 7@0", "update 7@1"}));
}

TEST(AssetCache, AnAssetRemovedFromTheListIsEvicted) {
	AssetCache<int> cache;
	GpuLog log;
	SyncTextures(cache, {Texture(7), Texture(8)}, log);
	SyncTextures(cache, {Texture(8)}, log);
	EXPECT_EQ(log.calls, (std::vector<std::string>{"upload 7@0", "upload 8@0", "unload 100"}));
	EXPECT_EQ(cache.Find(7), nullptr);
	EXPECT_NE(cache.Find(8), nullptr);
}

TEST(AssetCache, AnAssetListedAgainAfterEvictionIsUploadedAfresh) {
	AssetCache<int> cache;
	GpuLog log;
	SyncTextures(cache, {Texture(7)}, log);
	SyncTextures(cache, {}, log);
	SyncTextures(cache, {Texture(7)}, log);
	EXPECT_EQ(log.calls, (std::vector<std::string>{"upload 7@0", "unload 100", "upload 7@0"}));
}

TEST(AssetCache, OtherKindsOfAssetAreLeftAlone) {
	AssetCache<int> cache;
	GpuLog log;
	SyncTextures(cache, {{.id = 9, .kind = AssetType::Mesh}, {.id = 10, .kind = AssetType::Font}}, log);
	EXPECT_TRUE(log.calls.empty());
	EXPECT_EQ(cache.Size(), 0U);
}

TEST(AssetCache, AStaleCopyIsUpdatedWithNoVersionBump) {
	// An image's sampler changes with no version bump: `stale` sees it.
	AssetCache<int> cache;
	int updates = 0;
	bool moved = false;
	const auto sync = [&] {
		cache.Sync(
			std::vector{Texture(7)},
			AssetType::Texture,
			[](const FrameAsset&) { return 1; },
			[&updates](const FrameAsset&, int&) { ++updates; },
			[](const int&) {},
			[&moved](const FrameAsset&, const int&) { return moved; }
		);
	};
	sync();
	sync();
	moved = true;
	sync();
	EXPECT_EQ(updates, 1);
}

TEST(AssetCache, ClearEvictsEverything) {
	AssetCache<int> cache;
	GpuLog log;
	SyncTextures(cache, {Texture(7), Texture(8)}, log);
	int unloaded = 0;
	cache.Clear([&unloaded](const int&) { ++unloaded; });
	EXPECT_EQ(unloaded, 2);
	EXPECT_EQ(cache.Size(), 0U);
}

} // namespace
