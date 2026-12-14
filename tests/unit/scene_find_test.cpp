#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

using engine::scene::Active;
using engine::scene::SceneBase;

namespace {

struct FindTestScene {};

// Records its Load and Unload calls so a test sees which entity's Active drove them.
class RecordingScene : public SceneBase {
public:
	explicit RecordingScene(std::vector<std::string>& log) : log_(log) {}

	void Load([[maybe_unused]] flecs::world& world) override { log_.emplace_back("Load"); }
	void Unload([[maybe_unused]] flecs::world& world) override { log_.emplace_back("Unload"); }

private:
	std::vector<std::string>& log_;
};

// A headless world holding a system that carries the scene's identity tag, created before the scene so a lookup on
// the tag alone would match it first.
struct FindSceneWorld {
	// Declared before ctx so it outlives the world: world teardown removes Active, which runs Unload into this log.
	std::vector<std::string> log;
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();
	flecs::world& world = *ctx->GetWorld();
	flecs::entity decoy;
	flecs::entity scene;

	FindSceneWorld() {
		world.component<FindTestScene>(); // the decoy carries it before RegisterScene registers it
		decoy = world.system("TaggedSystem").kind(flecs::OnUpdate).run([](flecs::iter&) {});
		decoy.add<FindTestScene>();
		scene = engine::scene::RegisterScene<FindTestScene>(world, std::make_shared<RecordingScene>(log));
	}
};

} // namespace

TEST(FindScene, ReturnsTheSceneEntityNotASystemCarryingItsTag) {
	const FindSceneWorld w;
	EXPECT_EQ(engine::scene::FindScene<FindTestScene>(w.world), w.scene);
}

TEST(FindScene, IsInvalidWhenNoSceneIsRegistered) {
	const engine::EngineContext ctx;
	EXPECT_FALSE(engine::scene::FindScene<FindTestScene>(*ctx.GetWorld()));
}

TEST(FindScene, IsInvalidWhenOnlyANonSceneEntityCarriesTheTag) {
	const engine::EngineContext ctx;
	ctx.GetWorld()->component<FindTestScene>();
	ctx.GetWorld()->entity().add<FindTestScene>();
	EXPECT_FALSE(engine::scene::FindScene<FindTestScene>(*ctx.GetWorld()));
}

TEST(ActivateScene, ActivatesTheSceneAndLeavesATaggedSystemInactive) {
	FindSceneWorld w;
	engine::scene::ActivateScene<FindTestScene>(w.world);

	EXPECT_TRUE(w.scene.has<Active>());
	EXPECT_FALSE(w.decoy.has<Active>());
	EXPECT_EQ(w.log, std::vector<std::string>{"Load"});
}

TEST(ReloadScene, RunsUnloadThenLoadWithATaggedSystemPresent) {
	FindSceneWorld w;
	engine::scene::ActivateScene<FindTestScene>(w.world);
	w.log.clear();

	engine::scene::ReloadScene<FindTestScene>(w.world);

	EXPECT_TRUE(w.scene.has<Active>());
	EXPECT_FALSE(w.decoy.has<Active>());
	EXPECT_EQ(w.log, (std::vector<std::string>{"Unload", "Load"}));
}

// On a stage the reload's remove and add of Active queue together; the merge must still run both.
TEST(ReloadScene, RunsUnloadThenLoadFromASystem) {
	FindSceneWorld w;
	engine::scene::ActivateScene<FindTestScene>(w.world);
	w.log.clear();

	const auto reload = w.world.system("Reload").kind(0).run([](const flecs::iter& it) {
		engine::scene::ReloadScene<FindTestScene>(it.stage());
	});
	reload.run();

	EXPECT_TRUE(w.scene.has<Active>());
	EXPECT_EQ(w.log, (std::vector<std::string>{"Unload", "Load"}));
}
