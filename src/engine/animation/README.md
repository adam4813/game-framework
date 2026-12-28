# Animation

Kind-agnostic animation playback plus the skeletal mesh kind. Only the **skeletal** Animation Kind exists today; the
playback core (`AnimationPlayer`, `AdvanceAnimation`) knows nothing about meshes, so a sprite or spline kind can reuse
it later. Terms (Animation Kind, Animation Player) are in `docs/GLOSSARY.md`.

## Structure

- **animation_components.hpp** — the `UseAnimationSet` Asset Role, `AnimationPlayer`, the `UnboundAnimationWarned` tag.
- **animation_playback.hpp** — `AdvanceAnimation(player, dt)`, the pure playback step the system and the GTest share.
- **skeleton_sampler.hpp/cpp** — the skeletal kind's CPU sampler: `SampleChannel` (STEP, LINEAR with slerp for
  rotation, glTF's CUBICSPLINE), `BindChannels` (a clip's channels to skin joints by name), `ParentFirstOrder`,
  `PoseJoints` (local TRS, then up the parents into model space), `PosedBounds` and `UpdateSkeletonPose`.
- **animation_module.hpp/cpp** — reflection, the Asset Role, scripting registration, level loaders and systems.
- **animation.hpp** — public umbrella header.

Imported by `EngineContext` before the render module, which keeps each skinned model's `SkeletonPose` current
(`PoseSkeletons`, since `UseMesh` is its Asset Role) and hands it to the Renderer.

## Components

- `UseAnimationSet` — Asset Role (ADR 0012): `e.add<UseAnimationSet>(assets::LoadAnimationSet(world, path))` points
  the entity at the animation-set Asset of a model file, which holds every clip's name and duration
  (`assets::AnimationClips`, read with cgltf, so a headless world knows them). Shared by path and freed with its last
  user. Scripts: `e.GetAnimationSet()` / `e.SetAnimationSet(path)`.
- `AnimationPlayer { clip, clip_index, clip_duration, time, speed, loop, playing }` — per-entity playback state.
  `clip` is a name (empty means the first clip). `clip_index == -1` means no kind has bound the player yet.
  `time` and `clip_duration` are seconds.

- `SkeletonPose { joints, version, bounds, ... }` — a skinned model's Pose on the CPU, on each entity drawing a mesh
  Asset with a skin: the joints' model-space matrices (skin joint order, inverse binds not applied), a `version`
  bumped on each sample (0: never sampled) and `bounds`, the sphere around the posed joint spheres (a joint's radius
  is its farthest weighted vertex in bind space), in the model's frame. The rest is bookkeeping: the `PoseKey`
  (mesh, set, clip, time) it was sampled at, and the bound clip's joint per channel.

The Pose reaches the Renderer as a `render::SkinPose` over `RenderFrame::joint_matrices`.

## Systems

- `BindSkeletalClips` (`OnUpdate`) — resolves `clip` to `clip_index` and `clip_duration` from the animation-set
  Asset's clips. An unknown name warns once and falls back to clip 0.
- `AdvanceAnimation` (`OnUpdate`, `Pausable`, `GameScene`) — `time += dt · max(speed, 0)`. Looping wraps with `fmod`;
  otherwise `time` clamps to `clip_duration` and `playing` becomes false. An unbound player warns once per entity and
  is skipped.
- `AttachSkeletonPoses`, `PoseSkeletons` (render module, `OnUpdate` after the two above, `GameScene`, not `Pausable`)
  — give each skinned model a `SkeletonPose` and sample it: the bound clip at the player's time, only when the time,
  clip or animation set changed, so a paused or stopped model costs nothing. With no bound player it holds the rest
  pose, sampled once. One clip per player, no blending. Channels naming no joint of the skin are ignored and logged
  once per binding; joints no channel drives keep their rest transform.

## Level JSON

```json
"mesh":                   { "path": "models/character.glb" },
"skeletal_animation_set": { "path": "models/character.glb" },
"animation":              { "clip": "", "speed": 1.0, "loop": true, "playing": true }
```

Every `animation` field is optional, so `"animation": {}` loops the first clip at normal speed. Two entities that
share a model play independently. Lit like everything else, point lights included.

## Backend notes

- A clip's length is `frameCount × 17 ms` (raylib resamples glTF clips to a fixed step), and the frame shown is
  `floor(time · 1000/17) mod frameCount`. Both stay inside the backend.
- Skinning is GPU only, through the skinned lit program (`lit_skinned.vs` + `lit.fs`). It supports **64 bones**
  (`MAX_BONES`); a model with more joints logs one error and draws in its bind pose.
- The bone matrices are set immediately before each entity's draw, so entities sharing a model can be at different
  frames in the same frame.
