// The Tilemap scene's player walks tile by tile from the "move" Action's keys.

#include <gtest/gtest.h>

#include "engine_world.hpp"
#include "game/game.hpp"
#include "game/tilemap_scene.hpp"

using namespace engine;
namespace KeyCode = engine::input::KeyCode;

namespace {

struct TilemapWorld : test_support::EngineWorld {
	TilemapWorld() :
			EngineWorld(SANDBOX_TEST_ASSET_DIR, [](EngineContext& context) {
				context.GetWorld()->import<game::GameModule>();
			}) {
		scene::ActivateScene<game::TilemapSceneTag>(World());
		Step(2);
	}

	// The player's tile, relative to where it spawns.
	[[nodiscard]] glm::ivec2 Walked() const {
		const auto& tile = Lookup("TilemapSceneRoot::Player").get<tilemap::GridPosition>();
		return {tile.x - 31, tile.z - 60};
	}
};

// The camera looks down with +Z up the screen, so right is -X.
TEST(GridMovement, ATapMovesOneTileInTheKeysDirection) {
	TilemapWorld sandbox;
	const auto tap = [&sandbox](const int key) {
		const glm::ivec2 before = sandbox.Walked();
		sandbox.Tap(key);
		sandbox.StepSeconds(0.5F);
		return sandbox.Walked() - before;
	};

	EXPECT_EQ(tap(KeyCode::W), glm::ivec2(0, 1));
	EXPECT_EQ(tap(KeyCode::Down), glm::ivec2(0, -1));
	EXPECT_EQ(tap(KeyCode::D), glm::ivec2(-1, 0));
	EXPECT_EQ(tap(KeyCode::Left), glm::ivec2(1, 0));
}

TEST(GridMovement, HoldingKeepsWalkingAndASecondKeyTurnsItDiagonal) {
	TilemapWorld sandbox;

	sandbox.Hold(KeyCode::D);
	sandbox.StepSeconds(0.5F);
	const glm::ivec2 straight = sandbox.Walked();
	sandbox.Hold(KeyCode::W);
	sandbox.StepSeconds(0.5F);
	const glm::ivec2 diagonal = sandbox.Walked() - straight;

	EXPECT_EQ(straight, glm::ivec2(-4, 0));
	EXPECT_EQ(diagonal, glm::ivec2(-2, 2));
}

} // namespace
