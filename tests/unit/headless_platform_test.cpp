#include <filesystem>
#include <memory>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "temp_directory.hpp"

using engine::platform::HeadlessPlatform;
using engine::platform::PlatformRef;
using test_support::TempDirectory;

namespace {

TEST(HeadlessPlatform, AnAssetPathResolvesAgainstTheGivenDirectory) {
	const engine::EngineContext ctx{std::make_unique<HeadlessPlatform>("/srv/game/assets")};

	EXPECT_EQ(engine::assets::ResolveAsset(*ctx.GetWorld(), "models/room.glb"), "/srv/game/assets/models/room.glb");
}

TEST(HeadlessPlatform, AWorldLoadsALevelFileByAssetPath) {
	const TempDirectory assets{"headless_platform_test_assets"};
	assets.Write(
		"levels/beacon.json",
		R"({"entities": [{"name": "Beacon", "components": {"transform": {"position": [1.0, 2.0, 3.0]}}}]})"
	);
	engine::EngineContext ctx{std::make_unique<HeadlessPlatform>(assets.Path().generic_string())};
	auto& world = *ctx.GetWorld();

	ASSERT_EQ(engine::level::LoadLevel(world, engine::assets::ResolveAsset(world, "levels/beacon.json")), 1);

	const auto beacon = world.lookup("Beacon");
	ASSERT_TRUE(beacon.is_valid());
	EXPECT_EQ(beacon.get<engine::spatial::Transform>().position, glm::vec3(1.0F, 2.0F, 3.0F));
}

TEST(HeadlessPlatform, AWorldCreatedWithoutAPlatformRunsOnAHeadlessOne) {
	const engine::EngineContext ctx;

	const auto* platform = ctx.GetWorld()->get<PlatformRef>().ptr;
	ASSERT_NE(platform, nullptr);
	EXPECT_FALSE(platform->HasWindow());
	EXPECT_EQ(platform->AssetDirectory(), ".");
}

} // namespace
