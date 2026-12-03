#include <memory>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

using engine::spatial::Transform;
using engine::spatial::WorldTransform;

namespace {

constexpr float kDt = 1.0F / 60.0F;

struct Tag {};
struct Payload {
	int value{0};
};

struct GameTestScene {};
class GameLikeScene final : public engine::scene::SceneBase {};

struct World {
	std::unique_ptr<engine::EngineContext> ctx =
		std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>());
	flecs::world& world = *ctx->GetWorld();

	World() {
		world.component<Tag>();
		world.component<Payload>();
		ctx->GetModuleRegistry().Import(world, {"dialog"});
		engine::scene::RegisterScene<GameTestScene>(world, std::make_shared<GameLikeScene>());
	}

	// Called after a test registers its systems: ActivateScene builds the pipelines from what exists.
	void Activate() const { engine::scene::ActivateScene<GameTestScene>(world); }
};

// The Crabnado shape: a system spawns an entity with tags and data added first and Transform set last,
// plus two children with local offsets. Children are created before or after the parent's Transform.
class TransformFirstFrame : public testing::TestWithParam<bool> {};

TEST_P(TransformFirstFrame, ASpawnedEntityAndItsChildrenAreComposedBeforePreStore) {
	World w;
	const bool children_first = GetParam();
	bool spawned = false;
	flecs::entity parent;
	flecs::entity child_a;
	flecs::entity child_b;

	w.world.system("Spawner").kind(flecs::OnUpdate).write<Transform>().run([&](flecs::iter& it) {
		while (it.next()) {}
		if (spawned) return;
		spawned = true;
		const flecs::world world = it.world();
		parent = world.entity();
		parent.add<Tag>().set<Payload>({7});
		const auto make_children = [&] {
			child_a = world.entity().child_of(parent).set<Transform>({.position = {0.0F, 2.0F, 0.0F}});
			child_b = world.entity().child_of(parent).set<Transform>({.position = {0.0F, 0.0F, 3.0F}});
		};
		if (children_first) make_children();
		parent.set<Transform>({.position = {10.0F, 0.0F, 0.0F}});
		if (!children_first) make_children();
	});

	glm::vec3 seen_parent{-1.0F};
	glm::vec3 seen_a{-1.0F};
	glm::vec3 seen_b{-1.0F};
	w.world.system("Observer").kind(flecs::PostUpdate).read<Transform>().run([&](flecs::iter& it) {
		while (it.next()) {}
		if (!parent || !parent.has<WorldTransform>()) return;
		seen_parent = parent.get<WorldTransform>().position;
		seen_a = child_a.get<WorldTransform>().position;
		seen_b = child_b.get<WorldTransform>().position;
	});

	w.Activate();
	engine::fixed_step::RunFrame(w.world, kDt);

	EXPECT_EQ(seen_parent, glm::vec3(10.0F, 0.0F, 0.0F));
	EXPECT_EQ(seen_a, glm::vec3(10.0F, 2.0F, 0.0F));
	EXPECT_EQ(seen_b, glm::vec3(10.0F, 0.0F, 3.0F));
}

TEST_P(TransformFirstFrame, TheSameHoldsWhileTheSceneIsPaused) {
	World w;
	const bool children_first = GetParam();
	bool spawned = false;
	flecs::entity parent;
	flecs::entity child_a;

	w.world.system("Spawner").kind(flecs::OnUpdate).write<Transform>().run([&](flecs::iter& it) {
		while (it.next()) {}
		if (spawned) return;
		spawned = true;
		const flecs::world world = it.world();
		parent = world.entity();
		parent.add<Tag>().set<Payload>({7});
		if (children_first) child_a = world.entity().child_of(parent).set<Transform>({.position = {0.0F, 2.0F, 0.0F}});
		parent.set<Transform>({.position = {10.0F, 0.0F, 0.0F}});
		if (!children_first) child_a = world.entity().child_of(parent).set<Transform>({.position = {0.0F, 2.0F, 0.0F}});
	});

	w.Activate();
	w.world.add<engine::scene::Paused>();
	engine::fixed_step::RunFrame(w.world, kDt);

	ASSERT_TRUE(parent);
	EXPECT_EQ(parent.get<WorldTransform>().position, glm::vec3(10.0F, 0.0F, 0.0F));
	EXPECT_EQ(child_a.get<WorldTransform>().position, glm::vec3(10.0F, 2.0F, 0.0F));
}

INSTANTIATE_TEST_SUITE_P(
	ChildOrder,
	TransformFirstFrame,
	testing::Bool(),
	[](const testing::TestParamInfo<bool>& info) { return info.param ? "ChildrenFirst" : "ChildrenAfter"; }
);

TEST(TransformWhilePaused, ADialogTweenOnAParentMovesItsChildEachFrame) {
	World w;
	const flecs::entity parent = w.world.entity().set<Transform>({.position = {0.0F, 0.0F, 0.0F}});
	const flecs::entity child = w.world.entity().child_of(parent).set<Transform>({.position = {0.0F, 2.0F, 0.0F}});
	parent.set<engine::dialog::DialogTween>(
		{.from = {0.0F, 0.0F, 0.0F}, .to = {10.0F, 0.0F, 0.0F}, .duration = 1.0F, .resolve = false}
	);

	w.Activate();
	w.world.add<engine::scene::Paused>();
	float last_x = -1.0F;
	for (int i = 0; i < 3; ++i) {
		engine::fixed_step::RunFrame(w.world, 0.1F);
		const glm::vec3 p = parent.get<WorldTransform>().position;
		const glm::vec3 c = child.get<WorldTransform>().position;
		EXPECT_GT(p.x, last_x);
		EXPECT_NEAR(p.x, static_cast<float>(i + 1), 1e-3F);
		EXPECT_NEAR(c.x, p.x, 1e-4F);
		EXPECT_NEAR(c.y, 2.0F, 1e-4F);
		last_x = p.x;
	}
}

} // namespace
