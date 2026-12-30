#pragma once

#include <flecs.h>

#include "engine/engine.hpp"

namespace game {

// Identity tag for the shadows demo scene.
struct ShadowsSceneTag {};

// Demo of every kind of shadow, each in its own place: the sun's in a yard, a spot light's and a point light's in two
// rooms the sun doesn't reach. Authored in assets/levels/shadows_demo.level.json, movement included (scripts). P pauses
// all of it (ecs::Paused); the arrow keys move one caster, HandCaster, paused or not. 1 to 4 pick a view. Escape
// returns to the title.
class ShadowsScene : public engine::scene::SceneBase {
public:
	void Load(flecs::world& world) override;
	void HandleInput(const flecs::world& world, const engine::input::InputState& input) override;
	void Tick(const flecs::world& world, float deltaTime) override;
	void
	DrawUI(const flecs::world& world, const engine::input::InputState& input, engine::draw2d::DrawList& list) override;
	void Unload(flecs::world& world) override;

private:
	// Puts the Camera and its Focus where the level's View<n> and View<n>Aim are.
	void ShowView(const flecs::world& world, int view) const;

	flecs::entity sceneRoot_;
};

} // namespace game
