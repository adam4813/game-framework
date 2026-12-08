// A tilemap bakes its grid into a runtime mesh Asset it points at through UseMesh. The tilemap made the Asset, so it
// destroys it: when the grid is baked again and when the Tilemap goes. Streaming the ring buffer writes the Asset's
// UVs and colors, never the renderer.

#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::assets::MeshData;
using engine::render::UseMesh;
using engine::tilemap::Tilemap;

namespace {

constexpr uint32_t kMapTiles = 64;

// A headless world with the tilemap module and a perspective camera 10 up, which sizes a viewport tilemap's ring
// buffer to about 20 tiles a side: smaller than the map, so it streams.
struct TilemapWorld : test_support::EngineWorld {
	TilemapWorld() :
			EngineWorld(".", [](engine::EngineContext& ctx) {
				ctx.GetModuleRegistry().Import(*ctx.GetWorld(), {"tilemap"});
			}) {
		World().entity("Camera").set<engine::render::Camera>({}).set<engine::spatial::Transform>(
			{.position = {0, 10, 0}}
		);
	}

	// A kMapTiles-square map of tile 0 with its own one-tile TileSet and an untextured sprite atlas.
	[[nodiscard]] flecs::entity Map() const {
		engine::tilemap::TileSet tiles;
		tiles.tiles[0] = {.id = 0, .name = "grass"};
		const flecs::entity atlas = World().entity().set<engine::render::SpriteAtlas>({});
		return World()
			.entity()
			.add<engine::render::UseSpriteAtlas>(atlas)
			.set<engine::tilemap::TileSet>(tiles)
			.set<Tilemap>(
				{.width = kMapTiles,
				 .height = kMapTiles,
				 .tile_ids = std::vector<uint32_t>(static_cast<size_t>(kMapTiles) * kMapTiles, 0)}
			);
	}
};

TEST(TilemapMesh, TheBakedGridIsARuntimeMeshAssetTheTilemapUses) {
	const TilemapWorld w;
	const flecs::entity map = w.Map();

	const flecs::entity mesh = map.target<UseMesh>();
	ASSERT_TRUE(mesh);
	EXPECT_FALSE(mesh.has<engine::assets::AssetPath>());
	EXPECT_FALSE(mesh.get<MeshData>().positions.empty());
}

TEST(TilemapMesh, TheMeshGoesWithTheTilemap) {
	const TilemapWorld w;
	const flecs::entity map = w.Map();
	const flecs::entity mesh = map.target<UseMesh>();

	map.destruct();

	EXPECT_FALSE(mesh.is_alive());
	EXPECT_EQ(w.World().count<MeshData>(), 0);
}

TEST(TilemapMesh, BakingAgainReplacesTheMesh) {
	const TilemapWorld w;
	const flecs::entity map = w.Map();
	const flecs::entity first = map.target<UseMesh>();

	map.modified<Tilemap>();

	EXPECT_FALSE(first.is_alive());
	EXPECT_TRUE(map.target<UseMesh>());
	EXPECT_EQ(w.World().count<MeshData>(), 1);
}

TEST(TilemapMesh, StreamingWritesTheMeshAssetAndBumpsItsVersion) {
	const TilemapWorld w;
	const flecs::entity map = w.Map();
	const flecs::entity mesh = map.target<UseMesh>();

	// No follow target: the buffer centers on the middle of the map, away from the origin it was baked at.
	test_support::RunSystem(w.World(), "TilemapStreamingUpdate");

	EXPECT_GT(mesh.get<MeshData>().version, 0U);
}

} // namespace
