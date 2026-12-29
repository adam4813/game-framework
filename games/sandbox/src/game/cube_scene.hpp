#pragma once

#include <functional>

#include <flecs.h>

#include "cube_stress.hpp"
#include "engine/engine.hpp"
#include "frame_timing.hpp"

namespace game {

// Identity tag for the cube/3D demo scene (used to identify and switch to this scene)
struct CubeSceneTag {};

// Main gameplay scene with 3D physics demo.
class CubeScene : public engine::scene::SceneBase {
public:
	explicit CubeScene() = default;
	~CubeScene() override = default;

	void Load(flecs::world& world) override;
	void Tick(const flecs::world& world, float deltaTime) override;
	void HandleInput(const flecs::world& world, const engine::input::InputState& input) override;
	void
	DrawUI(const flecs::world& world, const engine::input::InputState& input, engine::draw2d::DrawList& list) override;
	void Unload(flecs::world& world) override;

	// Callback when quit button is pressed.
	std::function<void(const flecs::world&)> onQuitPressed;

private:
	void SetupPhysicsDemo(const flecs::world& world) const;
	void SetupRuntimeAlbedo(const flecs::world& world);
	void TickRuntimeAlbedo(float deltaTime);
	void BuildUI(const flecs::world& world);
	void TickStress(const flecs::world& world, float deltaTime);

	flecs::entity sceneRoot_;
	flecs::entity uiRoot_;
	flecs::entity hud_;
	flecs::entity pauseModal_;
	flecs::entity settingsModal_; // opened from the pause menu

	// Runtime albedo demo: an image Asset this scene makes and destroys, shown on the level's RuntimeAlbedoQuad and
	// refilled once a second.
	flecs::entity runtimeTexture_;
	int runtimeTextureStep_{0};
	float runtimeTextureTimer_{0.0F};

	// Draw-call stress (CubeStress): the cubes' root, the settings in effect (to notice a change from a key or the
	// Remote API) and the frame-time window being averaged.
	flecs::entity stressRoot_;
	CubeStress appliedStress_;
	FrameTimeWindow frameTimes_;
};

} // namespace game
