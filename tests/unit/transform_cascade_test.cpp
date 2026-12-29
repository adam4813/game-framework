#include <chrono>
#include <cstdio>
#include <memory>
#include <tuple>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"

using engine::physics::CollisionShape;
using engine::physics::MotionType;
using engine::physics::RigidBody;
using engine::spatial::Transform;
using engine::spatial::WorldTransform;

namespace {

constexpr float kTickDt = 1.0F / 60.0F;
constexpr int kChildren = 5000;

// A parent with kChildren static-body children, plus counters for the two paths that push a WorldTransform to Jolt:
// the PhysicsSetBodyTransform observer (one per OnSet) and PhysicsSyncToBackend (one per entity in a changed table).
struct CascadeWorld {
	std::unique_ptr<engine::EngineContext> ctx;
	flecs::entity parent;
	int on_sets = 0;
	int changed_pushes = 0;

	CascadeWorld() {
		ctx = std::make_unique<engine::EngineContext>();
		ctx->GetModuleRegistry().Import(World(), {"physics"});
		auto& w = World();
		parent = w.entity("Parent").set<Transform>({.position = {1.0F, 0.0F, 0.0F}});
		for (int i = 0; i < kChildren; ++i) {
			w.entity()
				.child_of(parent)
				.set<CollisionShape>({})
				.set<RigidBody>({.motion_type = MotionType::Static})
				.set<Transform>({.position = {static_cast<float>(i), 0.0F, 0.0F}});
		}
		std::ignore = w.observer<const WorldTransform>("CountOnSet")
						  .event(flecs::OnSet)
						  .with<RigidBody>()
						  .filter()
						  .each([this](const WorldTransform&) { ++on_sets; });
		std::ignore = w.system<const WorldTransform>("CountChanged")
						  .with<RigidBody>()
						  .filter()
						  .kind(flecs::OnValidate)
						  .detect_changes()
						  .run([this](flecs::iter& it) {
							  while (it.next()) {
								  if (it.changed()) changed_pushes += static_cast<int>(it.count());
							  }
						  });
		Frame(); // settle the spawn
		Frame();
		ResetCounts();
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void ResetCounts() {
		on_sets = 0;
		changed_pushes = 0;
	}

	// Runs one frame and returns its wall time. Counters keep counting until ResetCounts.
	double Frame() {
		const auto start = std::chrono::steady_clock::now();
		engine::fixed_step::RunFrame(World(), kTickDt);
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	}

	void Report(const char* label, const double ms) const {
		std::printf(
			"[cascade] %-28s on_sets=%5d changed_pushes=%5d frame=%.2f ms\n",
			label,
			on_sets,
			changed_pushes,
			ms
		);
	}
};

TEST(TransformCascade, AnIdleFrameSetsNothing) {
	CascadeWorld w;
	const double ms = w.Frame();
	w.Report("idle", ms);
	EXPECT_EQ(w.on_sets, 0);
	EXPECT_EQ(w.changed_pushes, 0);
}

TEST(TransformCascade, SettingTheParentToTheSameValueSetsNoDescendant) {
	CascadeWorld w;
	w.parent.set<Transform>(w.parent.get<Transform>());
	const double ms = w.Frame();
	w.Report("parent same value", ms);
	EXPECT_EQ(w.on_sets, 0);
	EXPECT_EQ(w.changed_pushes, 0);
}

TEST(TransformCascade, SettingTheParentToTheSameValueInASystemSetsNoDescendant) {
	CascadeWorld w;
	const flecs::entity parent = w.parent;
	std::ignore = w.World().system("SetParent").kind(flecs::OnUpdate).run([parent](const flecs::iter& it) {
		it.stage().entity(parent).set<Transform>(parent.get<Transform>());
	});
	w.Frame(); // the queued set merges after its system, so its pushes land a frame later
	w.ResetCounts();
	const double ms = w.Frame();
	w.Report("parent same value (system)", ms);
	EXPECT_EQ(w.on_sets, 0);
	EXPECT_EQ(w.changed_pushes, 0);
}

TEST(TransformCascade, MovingTheParentMovesEveryChildBody) {
	CascadeWorld w;
	w.parent.set<Transform>({.position = {2.0F, 0.0F, 0.0F}});
	const double ms = w.Frame();
	w.Report("parent new value", ms);
	EXPECT_EQ(w.on_sets, kChildren);
	const flecs::entity child =
		w.World().query_builder<const Transform>().with(flecs::ChildOf, w.parent).build().first();
	EXPECT_NEAR(child.get<WorldTransform>().position.x, child.get<Transform>().position.x + 2.0F, 1e-4F);
}

TEST(TransformCascade, AChildSetBeforeItsParentComposesAgainstIt) {
	CascadeWorld w;
	const flecs::world stage = w.World().get_stage(0);
	const flecs::entity p = stage.entity().set<Transform>({.position = {10.0F, 0.0F, 0.0F}});
	const flecs::entity c = stage.entity().child_of(p).set<Transform>({.position = {1.0F, 0.0F, 0.0F}});
	stage.merge();
	EXPECT_NEAR(c.get<WorldTransform>().position.x, 11.0F, 1e-4F);
}

TEST(TransformCascade, AnEntityFollowsItsParentAgainOnceItsRigidBodyIsRemoved) {
	CascadeWorld w;
	const flecs::entity child =
		w.World().query_builder<const Transform>().with(flecs::ChildOf, w.parent).build().first();
	const float local = child.get<Transform>().position.x;

	// A Transform written in place raises no OnSet, so only TransformPropagation can carry it to the children.
	const auto move_parent = [&w](const float x) {
		w.parent.get_mut<Transform>().position.x = x;
		w.Frame();
	};
	move_parent(5.0F);
	EXPECT_NEAR(child.get<WorldTransform>().position.x, local + 1.0F, 1e-4F) << "physics owns the body's transform";

	child.remove<RigidBody>();
	move_parent(7.0F);
	EXPECT_NEAR(child.get<WorldTransform>().position.x, local + 7.0F, 1e-4F);

	child.set<RigidBody>({.motion_type = MotionType::Static});
	move_parent(9.0F);
	EXPECT_NEAR(child.get<WorldTransform>().position.x, local + 7.0F, 1e-4F) << "and owns it again";
}

} // namespace
