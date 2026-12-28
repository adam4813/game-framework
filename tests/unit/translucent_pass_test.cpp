// The translucent pass, from a world to the Renderer's passes: Translucent entities leave the opaque passes and draw
// last, farthest first, keeping their alpha. The sort itself is DrawPasses's (render_passes_test).

#include <gtest/gtest.h>

#include <vector>

#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "gltf_writer.hpp"
#include "recording_renderer.hpp"

using test_support::RecordingRenderer;

namespace {

constexpr engine::core::Rgba kOpaque{.r = 200, .g = 200, .b = 200, .a = 255};
constexpr engine::core::Rgba kGlass{.r = 120, .g = 200, .b = 255, .a = 100};

// Two opaque objects at the back and three translucent ones in front, created nearest first so the pass must reorder.
struct MixedScene : test_support::RenderedWorld {
	flecs::entity mesh;

	MixedScene() {
		AddCamera();
		mesh = engine::assets::LoadMesh(World(), test_support::WriteQuadGlb("glass.glb").string());
		Cube("OpaqueCube", -10.0F, kOpaque);
		Model("OpaqueModel", -10.0F, kOpaque);
		Model("GlassNear", 0.0F, kGlass).add<engine::render::Translucent>();
		Model("GlassFar", -5.0F, kGlass).add<engine::render::Translucent>();
		Cube("GlassCube", -2.0F, kGlass).add<engine::render::Translucent>();
	}

	flecs::entity Cube(const char* name, const float z, const engine::core::Rgba color) const {
		return World()
			.entity(name)
			.set<engine::spatial::Transform>({.position = {0, 0, z}})
			.set<engine::render::CubePrimitive>({})
			.set<engine::render::Material>({.color = color});
	}

	flecs::entity Model(const char* name, const float z, const engine::core::Rgba color) const {
		return World()
			.entity(name)
			.set<engine::spatial::Transform>({.position = {0, 0, z}})
			.add<engine::render::UseMesh>(mesh)
			.set<engine::render::Material>({.color = color});
	}

	[[nodiscard]] flecs::entity_t Id(const char* name) const { return World().lookup(name).id(); }
};

std::vector<flecs::entity_t> EntitiesOf(const std::vector<RecordingRenderer::Drawn>& pass) {
	std::vector<flecs::entity_t> ids;
	for (const auto& d : pass) {
		ids.push_back(d.item.entity);
	}
	return ids;
}

TEST(TranslucentPass, TranslucentEntitiesSkipTheOpaquePasses) {
	MixedScene scene;
	scene.Frame();

	// The cube, then the model, both through the instanced batch.
	EXPECT_EQ(EntitiesOf(scene.renderer.batched), (std::vector{scene.Id("OpaqueCube"), scene.Id("OpaqueModel")}));
	EXPECT_TRUE(scene.renderer.direct.empty());
}

TEST(TranslucentPass, TranslucentEntitiesDrawFarthestFirst) {
	MixedScene scene;
	scene.Frame();

	// Back to front from the camera at (0, 0, 10), to each item's bounds center. The quad's node puts it at x = 10.5, so
	// the models measure from there: GlassFar (z = -5) is 18.3 away, GlassNear (z = 0) 14.5, and the cube (z = -2) 12.
	EXPECT_EQ(
		EntitiesOf(scene.renderer.translucent),
		(std::vector{scene.Id("GlassFar"), scene.Id("GlassNear"), scene.Id("GlassCube")})
	);
}

TEST(TranslucentPass, TranslucentDrawsKeepTheirAlpha) {
	MixedScene scene;
	scene.Frame();

	ASSERT_EQ(scene.renderer.translucent.size(), 3U);
	for (const auto& d : scene.renderer.translucent) {
		EXPECT_EQ(d.material.fields.color.a, kGlass.a);
	}
}

TEST(TranslucentPass, RemovingTheTagReturnsTheEntityToTheOpaquePass) {
	MixedScene scene;
	scene.World().lookup("GlassCube").remove<engine::render::Translucent>();
	scene.Frame();

	EXPECT_EQ(scene.renderer.batched.size(), 3U); // both cubes and the opaque model
	EXPECT_EQ(EntitiesOf(scene.renderer.translucent), (std::vector{scene.Id("GlassFar"), scene.Id("GlassNear")}));
}

TEST(TranslucentPass, AnOffScreenTranslucentEntityIsCulled) {
	MixedScene scene;
	scene.Cube("Behind", 50.0F, kGlass).add<engine::render::Translucent>(); // behind the camera
	scene.Frame();

	EXPECT_EQ(scene.renderer.translucent.size(), 3U);
	EXPECT_EQ(scene.renderer.Stats().culled, 1);
}

} // namespace
