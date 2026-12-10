#pragma once

#include <flecs.h>

#include "engine/engine.hpp"

namespace game {

// Identity tag for the translucent-pass demo scene.
struct TranslucentSceneTag {};

// Demo of the render translucent pass: two overlapping translucent robots (one skinned and animated) in front of an
// opaque one, a translucent cube and sphere in front of an opaque capsule, and a see-through cutout wall between the
// camera and its LookAt focus. Authored in assets/levels/translucent_demo.level.json; the wall is a runtime mesh
// Asset, so it is built here. Escape returns to the title.
class TranslucentScene : public engine::scene::SceneBase {
public:
	void InitializePipeline(const flecs::world& world) override;
	void Load(flecs::world& world) override;
	void HandleInput(const flecs::world& world, const engine::input::InputState& input) override;
	void Unload(flecs::world& world) override;

private:
	void BuildTranslucentWall(const flecs::world& world);

	flecs::entity sceneRoot_;
	flecs::entity wallMesh_; // the wall's runtime mesh Asset, which this scene made and destroys
};

} // namespace game
