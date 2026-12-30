#pragma once

#include <flecs.h>

#include "engine/ecs/ecs.hpp"
#include "engine/input/input.hpp"

namespace engine::draw2d {
struct DrawList;
} // namespace engine::draw2d

namespace engine::scene {

// Forward declarations
struct GameScene;
struct MenuScene;

// Base interface for a scene. A scene represents a distinct state or screen in the game
// (e.g., title screen, gameplay, pause menu, level select).
class SceneBase {
public:
	virtual ~SceneBase() = default;

	// Register any scene-specific loaders (e.g., level loaders, component loaders) with the world.
	virtual void RegisterLoaders([[maybe_unused]] const flecs::world& world) {}

	// Initializes and creates the scene's pipelines. Called when the scene component is added.
	//
	// The default is a gameplay scene: it excludes the ecs::MenuScene systems and is pausable (see BuildPipelines). A menu
	// scene overrides it with one line:
	//
	//   void InitializePipeline(const flecs::world& world) override {
	//       BuildPipelines(world, {.excluded_tag = world.id<ecs::GameScene>(), .pausable = false});
	//   }
	//
	// A scene whose "paused" means something else overrides it and assigns pipeline_, pausedPipeline_ and
	// fixedStepPipeline_ itself, from ecs::FramePipeline and ecs::FixedStepPipeline. Scene-specific systems should be a
	// child of the scene root entity.
	virtual void InitializePipeline(const flecs::world& world);

	// Called once when the scene becomes active.
	virtual void Load([[maybe_unused]] flecs::world& world) {}

	// Called once when the scene is being deactivated.
	virtual void Unload([[maybe_unused]] flecs::world& world) {}

	// Called every frame to update scene logic.
	// deltaTime: elapsed time since last frame in seconds.
	virtual void Tick([[maybe_unused]] const flecs::world& world, [[maybe_unused]] float deltaTime) {}

	// Called every frame to handle input events.
	virtual void
	HandleInput([[maybe_unused]] const flecs::world& world, [[maybe_unused]] const input::InputState& input) {}

	// Called every frame to render debug UI.
	virtual void DrawDebugUI() const {}

	// Called every frame to draw a 2D scene overlay (frame stats, a status line) by pushing onto `list`, the Frame's one
	// 2D list, already at draw2d::kSceneOverlayLayer: under every UI element, over the 3D scene. Runs in the OnUI phase;
	// the list is drawn after it. Buttons and HUD are UI elements instead (engine/ui).
	virtual void DrawUI(
		[[maybe_unused]] const flecs::world& world,
		[[maybe_unused]] const input::InputState& input,
		[[maybe_unused]] draw2d::DrawList& list
	) {}

	// Gets the pipeline entity for this scene (set during InitializePipeline).
	[[nodiscard]] flecs::entity GetPipeline() const { return pipeline_; }

	// Gets the pipeline to run while the game is paused. Defaults to the running pipeline
	// (i.e. no pausing). Scenes with pausable systems override InitializePipeline to build a
	// distinct pipeline that excludes engine::ecs::Pausable systems and assign it to
	// pausedPipeline_.
	[[nodiscard]] flecs::entity GetPausedPipeline() const { return pausedPipeline_ ? pausedPipeline_ : pipeline_; }

	// Gets the pipeline the fixed step runs once per Tick while this scene is active. Null when the scene built none,
	// and the fixed step then runs every FixedStep system.
	[[nodiscard]] flecs::entity GetFixedStepPipeline() const { return fixedStepPipeline_; }

protected:
	// The mode filter a scene's pipelines share.
	struct PipelineOptions {
		// The mode tag whose systems this scene leaves out: `world.id<ecs::MenuScene>()` for a gameplay scene,
		// `world.id<ecs::GameScene>()` for a menu.
		flecs::entity_t excluded_tag = 0;
		// Whether the scene has Pausable systems, so it needs a paused Frame pipeline.
		bool pausable = false;
	};

	// Builds every pipeline of a scene from one mode filter, so no pipeline can miss it: the Frame pipeline and the
	// fixed-step pipeline both leave out `excluded_tag`, and, when `pausable`, the paused Frame pipeline also leaves
	// out the Pausable systems. The fixed step has no paused variant, because pause stops the Ticks.
	void BuildPipelines(const flecs::world& world, const PipelineOptions& options);

	// Set by scene during InitializePipeline
	flecs::entity pipeline_;

	// Optional pipeline used while paused; falls back to pipeline_ when unset.
	flecs::entity pausedPipeline_;

	// Optional pipeline of the FixedStep systems this scene runs on each Tick.
	flecs::entity fixedStepPipeline_;
};

} // namespace engine::scene
