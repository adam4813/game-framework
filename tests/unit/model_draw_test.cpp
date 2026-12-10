// The drawing side of mesh and animation-set Assets (ADR 0012): the Renderer loads each model file and animation set
// once, draws every user of it, and frees it when the Asset is gone.

#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "gltf_writer.hpp"
#include "recording_renderer.hpp"

using engine::animation::UseAnimationSet;
using engine::render::Material;
using engine::render::RenderWith;
using engine::render::UseMesh;

namespace {

struct ModelDrawWorld : test_support::RenderedWorld {
	ModelDrawWorld() { AddCamera(); }

	flecs::entity Model(const flecs::entity mesh) const {
		return World().entity().set<engine::spatial::Transform>({}).set<Material>({}).add<UseMesh>(mesh);
	}
};

TEST(ModelDraw, AModelLoadsOnceAndDrawsForEachUser) {
	ModelDrawWorld w;
	const auto mesh = engine::assets::LoadMesh(w.World(), test_support::WriteQuadGlb("robot.glb").string());
	w.Model(mesh);
	w.Model(mesh);

	w.Frame(2);

	EXPECT_EQ(w.renderer.meshes.uploaded, std::vector{mesh.id()});
	ASSERT_EQ(w.renderer.batched.size(), 2U);
	EXPECT_EQ(w.renderer.batched[0].item.mesh, mesh.id());
	EXPECT_EQ(w.renderer.batched[1].item.mesh, mesh.id());
}

TEST(ModelDraw, TheModelIsFreedWhenItsLastUserGoes) {
	ModelDrawWorld w;
	const auto mesh = engine::assets::LoadMesh(w.World(), test_support::WriteQuadGlb("robot.glb").string());
	const flecs::entity_t id = mesh.id();
	const auto e = w.Model(mesh);
	w.Frame();

	e.destruct();
	w.Frame(2); // the Asset goes in the Frame after its last user

	EXPECT_EQ(w.renderer.meshes.unloaded, std::vector{id});
}

TEST(ModelDraw, AnInstanceOfAModelPrefabDrawsItsModel) {
	ModelDrawWorld w;
	const auto mesh = engine::assets::LoadMesh(w.World(), test_support::WriteQuadGlb("robot.glb").string());
	const auto prefab = w.World().prefab().set<Material>({}).add<UseMesh>(mesh);
	w.World().entity().is_a(prefab).set<engine::spatial::Transform>({});

	w.Frame();

	ASSERT_EQ(w.renderer.batched.size(), 1U);
	EXPECT_EQ(w.renderer.batched[0].item.mesh, mesh.id());
}

TEST(ModelDraw, AModelWithAnAnimationSetDrawsSkinnedAndNeverInTheBatch) {
	ModelDrawWorld w;
	const std::string path = test_support::WriteQuadGlb("walker.glb", {{.name = "A"}, {.name = "B"}}).string();
	const auto set = engine::assets::LoadAnimationSet(w.World(), path);
	w.Model(engine::assets::LoadMesh(w.World(), path))
		.add<UseAnimationSet>(set)
		.set<engine::animation::AnimationPlayer>({.clip = "B", .playing = false});

	w.Frame();

	EXPECT_EQ(w.renderer.animationSets.uploaded, std::vector{set.id()});
	ASSERT_EQ(w.renderer.direct.size(), 1U);
	EXPECT_NE(w.renderer.direct[0].item.extra, engine::render::kNoExtra);
	EXPECT_TRUE(w.renderer.batched.empty()); // not drawn a second time unskinned
}

TEST(ModelDraw, AMaterialsAlphaCutoffReachesItsDraw) {
	ModelDrawWorld w;
	const auto material = w.World().entity().set<Material>({.alpha_cutoff = 0.5F});
	w.World().entity().set<engine::spatial::Transform>({}).set<engine::render::CubePrimitive>({}).add<RenderWith>(
		material
	);

	w.Frame();

	ASSERT_EQ(w.renderer.batched.size(), 1U);
	EXPECT_FLOAT_EQ(w.renderer.batched[0].material.fields.alpha_cutoff, 0.5F);
}

} // namespace
