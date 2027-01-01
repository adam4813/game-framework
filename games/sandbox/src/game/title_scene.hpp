#pragma once

#include <flecs.h>

#include "engine/engine.hpp"

namespace game {

// Identity tag for the title scene (used to identify and switch to this scene)
struct TitleSceneTag {};

// Title screen scene. Its UI is built from retained engine::ui components in Load() and torn down
// in Unload(). Its scene list shows what AddToSceneList registered (scene_list.hpp).
class TitleScene : public engine::scene::SceneBase {
public:
	explicit TitleScene() = default;
	~TitleScene() override = default;

	void InitializePipeline(const flecs::world& world) override;
	void Load(flecs::world& world) override;
	void HandleInput(const flecs::world& world, const engine::input::InputState& input) override;
	void Unload(flecs::world& world) override;

private:
	flecs::entity uiRoot_;
};

} // namespace game
