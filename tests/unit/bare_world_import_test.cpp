#include <memory>
#include <set>
#include <string>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

// A bare flecs::world has nothing registered, so a module that uses a scene or pipeline type it neither imports nor
// registers asserts on first use. These tests import each module alone, so a new hidden dependency fails here.

namespace {

// These two set render components (SpherePrimitive, UseMesh), and RenderModule reads the Window only an EngineContext
// holds, so no bare world can host them. They import after RenderModule in a full engine world.
const std::set<std::string, std::less<>> kNeedsRenderStack{"particles", "tilemap"};

TEST(BareWorldImport, FixedStepModuleImportsAlone) {
	flecs::world world;
	world.import<engine::fixed_step::FixedStepModule>();
	EXPECT_TRUE(world.has<engine::fixed_step::FixedStepConfig>());
}

TEST(BareWorldImport, PhysicsModulesImportAloneWithoutFixedStep) {
	flecs::world world;
	world.import<engine::physics::PhysicsModule>();
	world.import<engine::physics::jolt::JoltModule>();
}

TEST(BareWorldImport, PhysicsModulesImportAfterFixedStep) {
	flecs::world world;
	world.import<engine::fixed_step::FixedStepModule>();
	world.import<engine::physics::PhysicsModule>();
	world.import<engine::physics::jolt::JoltModule>();
}

// Every optional module in the registry, each into its own bare world.
TEST(BareWorldImport, EachRegisteredModuleImportsAlone) {
	const engine::EngineContext ctx;
	const auto names = ctx.GetModuleRegistry().Names();
	ASSERT_FALSE(names.empty());
	for (const auto& name : names) {
		if (kNeedsRenderStack.contains(name)) {
			continue;
		}
		SCOPED_TRACE(name);
		flecs::world world;
		ctx.GetModuleRegistry().Import(world, name);
	}
}

} // namespace
