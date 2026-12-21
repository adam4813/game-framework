// A Game activates its first scene inside its module constructor, where the module is the scope. The scene's Load
// runs at the root scope all the same, so its root isn't filed under the module and closing the world with the scene
// active doesn't destroy that root twice (#316).

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

namespace {

struct ScopeTestSceneTag {};

// Builds a root with a label under it, like a title screen, and destroys the root on Unload.
class RootedScene : public engine::scene::SceneBase {
public:
	void Load(flecs::world& world) override {
		root_ = world.entity("ScopeTestRoot");
		std::ignore = engine::ui::CreateLabel(world, {.x = 0.0F, .y = 0.0F, .w = 100.0F, .h = 20.0F}, "Title", 64.0F)
						  .child_of(root_);
	}

	void Unload(flecs::world&) override {
		if (root_) {
			root_.destruct();
			root_ = flecs::entity{};
		}
	}

private:
	flecs::entity root_;
};

// Registers the scene and activates it from its constructor, as the Games' modules do.
struct ScopeTestModule {
	flecs::entity scope_after_activate;

	explicit ScopeTestModule(flecs::world& world) {
		world.module<ScopeTestModule>();
		std::ignore = engine::scene::RegisterScene<ScopeTestSceneTag>(world, std::make_shared<RootedScene>());
		engine::scene::ActivateScene<ScopeTestSceneTag>(world);
		scope_after_activate = world.get_scope();
	}
};

std::unique_ptr<engine::EngineContext> WorldWithSceneActivatedInModule() {
	auto ctx = std::make_unique<engine::EngineContext>();
	ctx->GetWorld()->import<ScopeTestModule>();
	return ctx;
}

} // namespace

TEST(SceneLoadScope, RootOfASceneActivatedInAModuleConstructorIsAtTheRootScope) {
	const auto ctx = WorldWithSceneActivatedInModule();
	const flecs::world& world = *ctx->GetWorld();

	const flecs::entity root = world.lookup("::ScopeTestRoot");
	ASSERT_TRUE(root) << "the scene root was not created at the root scope";
	EXPECT_FALSE(root.parent());
}

TEST(SceneLoadScope, ModuleScopeIsRestoredAfterLoad) {
	const auto ctx = WorldWithSceneActivatedInModule();
	const flecs::world& world = *ctx->GetWorld();

	EXPECT_EQ(world.get_mut<ScopeTestModule>().scope_after_activate, world.entity<ScopeTestModule>());
}

TEST(SceneLoadScope, WorldClosesWithTheSceneActive) {
	auto ctx = WorldWithSceneActivatedInModule();
	ASSERT_TRUE(engine::scene::FindScene<ScopeTestSceneTag>(*ctx->GetWorld()).has<engine::scene::Active>());

	ctx.reset(); // crashed: Unload destroyed the root while the world was deleting the module's subtree
}
