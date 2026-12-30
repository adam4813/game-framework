# Scene Module

Flecs module that owns scenes: registering them, switching the active one, running its lifecycle and pausing it. A
scene is a `SceneBase` instance held by a `SceneComponent` on an entity that also carries an identity tag.

## Structure

- **scene-base.hpp** — `SceneBase`, the interface a scene implements (`RegisterLoaders`, `InitializePipeline`, `Load`,
  `Unload`, `Tick`, `HandleInput`, `DrawDebugUI`, `DrawUI`) and its pipeline getters.
- **scene_components.hpp** — `SceneComponent` (holds the `shared_ptr<SceneBase>`), the `Active` and `Paused` tags and
  the `GameScene` / `MenuScene` mode tags.
- **scene_module.hpp** — `SceneManagementModule` plus the templated helpers `RegisterScene<Tag>`, `FindScene<Tag>`,
  `ActivateScene<Tag>` and `ReloadScene<Tag>`.
- **scene_module.cpp** — Constructor: registers the components, the `OnUI` and `OnUIFlush` phases, the `PauseScene()` / `ResumeScene()`
  script functions, the lifecycle observers and the per-frame systems.
- **scene.hpp** — Umbrella header; include this from game code.

## Usage

```cpp
world.import<engine::scene::SceneManagementModule>();

struct TitleScene {};  // identity tag, one per scene

class Title : public engine::scene::SceneBase {
public:
    void InitializePipeline(const flecs::world& world) override {
        BuildPipelines(world, {.excluded_tag = world.id<engine::ecs::GameScene>(), .pausable = false});
    }
    void Load(flecs::world& world) override { /* create the scene's entities */ }
    void Unload(flecs::world& world) override { /* destroy them */ }
    void DrawUI(const flecs::world& world, const engine::input::InputState& input, engine::draw2d::DrawList& list)
        override { /* push an overlay: list.PushText(...) */ }
};

engine::scene::RegisterScene<TitleScene>(world, std::make_shared<Title>());
engine::scene::ActivateScene<TitleScene>(world);   // deactivates the current scene first
engine::scene::ReloadScene<TitleScene>(world);     // Unload -> Load, same scene
world.add<engine::ecs::Paused>();                // pause; world.remove<Paused>() resumes
```

Scripts pause with `PauseScene()` and `ResumeScene()`.

### Lifecycle

- **Register**: `set<SceneComponent>` fires `OnSceneComponentAdded`, which calls `InitializePipeline`.
- **Activate**: adding `Active` fires `OnSceneActivate`, which sets the scene's pipeline and calls `Load`. `Load` gets
  the real world, so its changes apply at once and it can read back what it just created. It runs at the root scope,
  so a scene activated in a module constructor doesn't file its root under the module.
- **Deactivate**: removing `Active` fires `OnSceneDeactivate`, which calls `Unload` on the stage.
- **Pause**: adding or removing `Paused` on the world fires `OnPauseStateChanged`, which swaps the active scene's
  pipeline between `GetPipeline()` and `GetPausedPipeline()`. The paused pipeline leaves out `ecs::Pausable` systems.
  `GetPausedPipeline()` falls back to the running pipeline when a scene builds no paused one.
- **Fixed step**: a scene builds `fixedStepPipeline_` from `ecs::FixedStepPipeline` with the same mode filter as its
  Frame pipeline (see `engine/fixed_step/README.md`).

### Mode tags

`GameScene` and `MenuScene` mark systems for one scene category. A scene's pipeline excludes the other tag with
`.without<...>()`. A system with neither tag runs in every scene.

## Systems registered

| System               | Phase             | Runs on            | What it does                                      |
|----------------------|-------------------|--------------------|---------------------------------------------------|
| `ActiveSceneTick`    | `flecs::OnUpdate` | the `Active` scene | `SceneBase::Tick(world, dt)`                      |
| `ActiveSceneInput`   | `flecs::OnUpdate` | the `Active` scene | `SceneBase::HandleInput` with `input::InputState` |
| `ActiveSceneDebugUI` | `ecs::OnUI`       | the `Active` scene | `SceneBase::DrawDebugUI`                          |
| `ActiveSceneUI`      | `ecs::OnUI`       | the `Active` scene | `SceneBase::DrawUI` with `input::InputState` and the 2D list at `draw2d::kSceneOverlayLayer` |

`ecs::OnUI` depends on `flecs::OnStore`, and `ecs::OnUIFlush` on `OnUI`, so 2D UI composites over 3D output whatever the
module import order. A scene's `DrawUI` pushes onto the Frame's one 2D list (`draw2d::DrawList`) and never draws: the
UI module draws the list in `OnUIFlush`, the scene's overlay under every UI element.

Observers: `OnSceneComponentAdded`, `OnSceneActivate`, `OnSceneDeactivate`, `OnPauseStateChanged`.
