#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"

namespace dialog = engine::dialog;
using test_support::EngineWorld;

// A dialog keeps its node and actor between steps. A system that resolves it (a dialog button's click) must hand the next
// node's handler those entities in its own world, so a handler's changes to them are deferred with the system's.
TEST(DialogStage, AHandlerResolvedFromASystemGetsItsEntitiesInTheSystemsWorld) {
	const EngineWorld game;
	flecs::world& world = game.World();
	world.import<dialog::DialogModule>();

	const flecs::world_t* nodeWorld = nullptr;
	const flecs::world_t* actorWorld = nullptr;
	dialog::RegisterDialogNodeHandler(world, "pause_here", [](const dialog::DialogRunContext&) {
		return dialog::NodeResult{.flow = dialog::DialogFlow::Wait};
	});
	dialog::RegisterDialogNodeHandler(world, "record", [&](const dialog::DialogRunContext& ctx) {
		nodeWorld = ctx.node.world().c_ptr();
		actorWorld = ctx.actor.world().c_ptr();
		return dialog::NodeResult{.flow = dialog::DialogFlow::Wait};
	});

	const flecs::entity root = world.entity().set<dialog::DialogNode>({.type = "pause_here"});
	const flecs::entity next = world.entity().set<dialog::DialogNode>({.type = "record"});
	const flecs::entity runner = dialog::StartDialog(world, root, world.entity());

	const flecs::world_t* stage = nullptr;
	world.system()
		.run([&](const flecs::iter& it) {
			stage = it.world().c_ptr();
			dialog::ResolveDialog(it.world(), runner, next);
		})
		.run();

	ASSERT_NE(stage, nullptr);
	EXPECT_NE(stage, world.c_ptr());
	EXPECT_EQ(nodeWorld, stage);
	EXPECT_EQ(actorWorld, stage);
}
