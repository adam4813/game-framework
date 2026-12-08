#include "translucent_scene.hpp"

#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "title_scene.hpp"

using namespace engine;

namespace game {

namespace {

// The see-through wall: an upright quad between the camera and its focus, half opaque through its vertex alpha.
constexpr float kWallHalfWidth = 1.6F;
constexpr float kWallHeight = 3.0F;
constexpr glm::vec3 kWallPosition{0.0F, 0.0F, -1.5F};
constexpr float kWallOpacity = 0.5F;

} // namespace

void TranslucentScene::InitializePipeline(const flecs::world& world) {
	BuildPipelines(world, {.excluded_tag = world.id<scene::MenuScene>(), .pausable = false});
}

void TranslucentScene::Load(flecs::world& world) {
	sceneRoot_ = world.entity("TranslucentSceneRoot");
	level::LoadLevel(world, assets::ResolveAsset(world, "levels/translucent_demo.level.json"), sceneRoot_);
	BuildTranslucentWall(world);
}

// The wall is a Translucent runtime mesh drawn with the cutout shader, which reads the vertex alpha as plain opacity.
// The scene made the mesh Asset, so Unload destroys it.
void TranslucentScene::BuildTranslucentWall(const flecs::world& world) {
	wallMesh_ = assets::CreateMesh(
		world,
		{
			.positions =
				{
					{-kWallHalfWidth, 0.0F, 0.0F},
					{kWallHalfWidth, 0.0F, 0.0F},
					{kWallHalfWidth, kWallHeight, 0.0F},
					{-kWallHalfWidth, kWallHeight, 0.0F},
				},
			.indices = {0, 1, 2, 0, 2, 3},
			.colors = std::vector<glm::vec4>(4, glm::vec4{1.0F, 1.0F, 1.0F, kWallOpacity}),
			.uvs = {{0.0F, 2.0F}, {2.0F, 2.0F}, {2.0F, 0.0F}, {0.0F, 0.0F}},
		}
	);
	std::ignore =
		world.entity()
			.child_of(sceneRoot_)
			.set_name("TranslucentWall")
			.set<spatial::Transform>({.position = kWallPosition})
			.set<render::Material>(
				{.color = {.r = 255, .g = 255, .b = 255, .a = 255}, .cast_shadow = false, .double_sided = true}
			)
			.add<render::Albedo>(assets::LoadTexture(world, assets::ResolveAsset(world, "textures/checker.png")))
			.add<render::UseShader>(assets::LoadShader(
				world,
				{{.type = "vertex", .path = "tilemap.vs"}, {.type = "fragment", .path = "cutout.fs"}}
			))
			.add<render::UseMesh>(wallMesh_)
			.add<render::Translucent>();
}

void TranslucentScene::HandleInput(const flecs::world& world, const input::InputState& input) {
	if (input.keys[input::KeyCode::Escape].pressed) {
		scene::ActivateScene<TitleSceneTag>(world);
	}
}

void TranslucentScene::Unload(flecs::world& world) {
	if (sceneRoot_) {
		sceneRoot_.destruct();
		sceneRoot_ = flecs::entity{};
	}
	if (wallMesh_) {
		wallMesh_.destruct();
		wallMesh_ = flecs::entity{};
	}
	if (world.has<render::AmbientLight>()) {
		world.remove<render::AmbientLight>();
	}
}

} // namespace game
