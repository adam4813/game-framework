# Sandbox: where to find a working example

`src/game/` is the `sandbox` executable: engine demo scenes, not a game. None of them is a minimal template; each is
the working reference for a few engine features. Find the feature you need below, read that file, and copy the pattern.

## Adding a scene to the title list

Register the scene in `game.cpp`, and call `AddToSceneList` (`scene_list.hpp`) next to it:

```cpp
scene::RegisterScene<MySceneTag>(world, std::make_shared<MyScene>());
AddToSceneList(
	world,
	{.name = "My Scene", .activate = scene::ActivateScene<MySceneTag>, .description = "One line, optional"}
);
```

The title scene adds a row in registration order; its code doesn't change. The row's button is named after the letters
and digits of `name` (`MySceneButton`), so names must differ. Give the scene a way back to the title, and add a shot to
`tools/shoot-scenes.mjs` (its `probe` mode prints the row's position). Up and Down select a row and Enter opens it; the
keys are ignored while a modal is open or a text field has focus.

## Where to look

| Need | Look at |
| --- | --- |
| A scene's shape: pipeline, `Load`/`Unload` under one root entity, `Tick` | `synth_scene.cpp` (smallest), `cube_scene.cpp` |
| Scene content from a Level JSON (camera + `look_at`, lights, primitives, materials, `render_with` children, scripts) | `cube_scene.cpp` + `assets/levels/demo.level.json` |
| Game-registered level loaders and tags | `tilemap_scene.cpp` (`RegisterLoaders`, `bt_wanderer`) |
| A dialog tree built from script and started from a tile's `onenter` | `assets/scripts/tilemap_dialog.as`, `src/engine/dialog/dialog_module.cpp` (`RegisterScripting`) |
| Thousands of tinted primitives that stay one instanced draw call (inline `Material`, not `RenderWith`) | `src/engine/render/README.md` ("Many entities"), `games/crabnado/src/horde.cpp` |
| A texture made at runtime (`assets::CreateImage` / `UpdateImage`) as a lit mesh's albedo | `cube_scene.cpp` (`SetupRuntimeAlbedo`, `RuntimeAlbedoQuad` in `assets/levels/demo.level.json`) |
| A mesh and a texture made at runtime by a script (`self.CreateMesh`, `self.CreateImage`) | `assets/scripts/runtime_assets.as`, `ScriptedPennant` in `assets/levels/demo.level.json` |
| Translucent models and primitives (`"translucent": {}`), and a translucent cutout runtime mesh (`assets::CreateMesh`) | `translucent_scene.cpp` + `assets/levels/translucent_demo.level.json` |
| A surface shader of the game's own, with its own flag, texture and param, declared in the game's own `shaders.json` and set per material in level JSON (`"shader": {"path", "flags", "textures", "params"}`; WebGPU only) | `assets/shaders/sandbox/` + `StripedCube` in `assets/levels/translucent_demo.level.json`, `src/engine/render/README.md` ("Surface shaders") |
| Many point lights with a `range`, and reading their cost from `RenderStats` | `lights_scene.cpp` + `assets/levels/lights_demo.level.json` |
| A spot light in a level, aimed by `look_at`, and one a script adds and swings by its rotation, both casting shadows | `SphereSpotlight` and `SweepingSpotlight` in `assets/levels/demo.level.json`, `assets/scripts/spot_sweep.as`, `src/engine/render/README.md` ("Spot lights") |
| A point light with shadows in every direction | `LampLight` in `assets/levels/demo.level.json`, `src/engine/render/README.md` ("Point and spot light shadows") |
| Every kind of shadow side by side: the sun's, a spot light's and a point light's, thin, large and moving casters, a skinned one, and a windmill out of view whose shadow is in it. P pauses the casters, the arrow keys move one even then, 1 to 4 pick a view | `shadows_scene.cpp` + `assets/levels/shadows_demo.level.json` |
| Scripted movement along or around an axis the level picks, by turning the host's parent | `assets/scripts/slide.as`, `assets/scripts/sign_spin.as`, `SunRail` and `Windmill` in `assets/levels/shadows_demo.level.json` |
| Mouselook: asking for the cursor lock (`input::CursorLock`) and turning the camera while the window holds it | `lights_scene.cpp` (`Mouselook`, M toggles it), `src/engine/input/README.md` ("Cursor lock") |
| Fullscreen as a saved setting, and the Frame rate changed at runtime (`window::WindowSettings`) | `display_settings.cpp`, `frame_timing.cpp` (`SetFrameRateUncapped`; U in Lights and Cube), `src/engine/window/README.md` |
| A draw-call stress: 5,200 or 20,000 cubes spread over many tables (shared and inline materials, spinning parents), with its frame time read over the Remote API (`CubeStress`) | `cube_stress.cpp`, `cube_scene.cpp` (keys 7 to 9) |
| Physics raycasts (hit-scan) and sphere casts (C toggles) against rigid bodies and a character, with the hit marked and read back | `raycast_scene.cpp` + `assets/levels/raycast_demo.level.json`, `src/engine/physics/README.md` ("Queries") |
| A continuous particle emitter (`particle_emitter` in JSON) | `assets/levels/demo.level.json`, `src/engine/particles/README.md` |
| Timers, cooldowns and tweens (a pulse, a fade) | `assets/scripts/timer_tween_demo.as`, `src/engine/timer/README.md` |
| Building a `GridNavGraph` and sending path requests | `tilemap_scene.cpp` (`SetupPathfindingAgent`), `src/engine/pathfinding/README.md` |
| A depth-tested 3D line between world points, hidden by geometry in front (`LineQueue`) | `cube_scene.cpp` (`kOccludedLines`, `Tick`), `src/engine/render/README.md` ("3D lines") |
| A 3D debug overlay: project world points onto the Canvas and push lines onto the 2D list (`draw2d::DrawList`) in `OnUI`, toggled by F3 | `PathDebugDrawSystem` in `src/engine/pathfinding/pathfinding_module.cpp` |
| An ImGui panel | `EngineDebugPanel` in `src/engine/dev_panels/dev_panels_module.cpp` |
| Retained 2D UI (labels, buttons, sliders, prompts, pause modal) | `synth_scene.cpp`, `cube_scene.cpp` (`BuildUI`) |
| A scrolling list built from registered entries, with keyboard selection that scrolls into view (`ScrollRect` + `Stack`) | `scene_list.cpp` |
| The Action Map: every key the sandbox reads, as named Actions in one JSON asset | `assets/input/actions.json`, loaded in `game.cpp`, `src/engine/input/README.md` ("Action Map") |
| Reading an Action: a press in C++, an axis, a press in a script | `raycast_scene.cpp` (`HandleInput`), `shadows_scene.cpp` (`Tick`), `assets/scripts/cube_jump.as` |
| Reacting to an Action's event, for as long as the scene lives | `synth_scene.cpp` (`Load`: `ActionPressed`) |
| Walking a grid-locked player by an Action (`GridMover::axis`) | `tilemap_scene.cpp` (`RegisterInputSystems`) |
| Repeating while an Action is held | `list_move` in `assets/input/actions.json`, `scene_list.cpp` (`HandleSceneListInput`) |
| Script-facing functions and callbacks | `src/engine/dialog/dialog_module.cpp` (`RegisterScripting`), `assets/scripts/tile_callback_demo.as`, `assets/scripts/tilemap_dialog.as` |
| Save data | `meta_save_example.cpp`, `save_ui.cpp` |

## Gaps (no example yet)

- **One-shot particle bursts.** `ParticleEmitter` is rate-based. A burst (e.g. a puff when something lands) needs an
  emitter turned on for a frame or a short lifetime; there is no burst API.
- **Relationship-driven gameplay state** (one entity *carries* or *holds* another). The engine
  relationships (`RenderWith`, `LookAt`, `UseRegistry`) show the declaration and loader side only.
