# Render migration guide

Every game-facing change made by render phases 1 to 4 (spec #148), in old-to-new form. Every game has migrated
to phase 1 and is back in the build. A later phase that breaks a game either migrates it in the same PR or takes it out
of the build again (`games/<name>/OUT_OF_BUILD.md`); that game comes back by working through this page, then deletes its
marker. This page is deleted once phase 4 is done and every game is in the build.

## Adding an entry

An engine PR that breaks a game-facing API adds its entries here, in the same PR, so they are reviewed with the change.

- Put each entry under the section for its kind. A change that touches two kinds (a component and its JSON field, say)
  gets an entry in each.
- Give the old form, the new form, and the PR. Add a line of notes when the change isn't one-for-one: a default that
  moved, a behavior that differs, a step the game must add.
- Name the games known to use the old form, so each game can find its own work.

```markdown
### `OldName` → `NewName` (#NNN)

Old: `the call, component, field, shader or path as games write it today`
New: `what they write instead`
Used by: Crabnado, Farm.

Notes, only when the swap isn't one-for-one.
```

## Calls

Engine functions a game calls, including the methods of the old `Platform` (removed in #229).

### `Platform::SetOcclusionFade` → removed (#232)

Old: `platform.SetOcclusionFade(platform::OcclusionFadeParams{...})`, and `DrawMaterial::fade_transparent`
New: nothing. The old occluder fade is deleted; a new one comes after phase 4.
Used by: none outside the engine.

Farm's own occluder code (`occluder_fade.hpp`, `FarmWorldScene::RebuildObjectMeshes`) never called it: it moves the
objects in front of the player into a second `DynamicMesh` tagged `render::Translucent`, with `kOccluderAlpha` baked
into the vertex alpha. That keeps working unchanged, since vertex alpha is plain opacity in every engine shader.

### `assets::LoadTexture` → returns a texture Asset entity (#235)

Old: `const int handle = assets::LoadTexture(world, path);` and later
`assets::Release(world, assets::AssetType::Texture, path)`
New: `const flecs::entity texture = assets::LoadTexture(world, path);`, used through an Asset Role pair
(`material.add<render::Albedo>(texture)`). The Asset is freed when the last pair targeting it goes, so there is no
`Release`.
Used by: Crabnado (`arena_scene.cpp`, `story_comic.cpp`, `upgrades.cpp`).

Crabnado uses the handle for 2D UI (`Panel`, `UIImage`, upgrade icons), and Football's `title_scene.cpp` and
`football_scene.cpp` call `Platform::LoadTexture` for theirs. The 2D list and the UI components take image Assets
(#219, below), so both load with `assets::LoadTexture`.

A table of textures shown only now and then (Crabnado's upgrade icons) needs a user of its own for each, or the first
one swapped out is freed and the table names a dead entity: `world.entity().add<ui::PanelTexture>(texture)`, kept as
long as the table.

### Runtime albedo: `Platform::UploadTexture` + `AlbedoMap` → `assets::CreateImage` (#235)

Old: `tex = platform.UploadTexture(w, h, rgba)`, `e.set<render::AlbedoMap>({.path = "", .handle = tex})`,
`platform.UpdateTexture(tex, rgba)`, `platform.UnloadTexture(tex)`
New: `image = assets::CreateImage(world, w, h, rgba)`, `e.add<render::Albedo>(image)`; to change it, write
`image.get_mut<assets::ImageData>().rgba` and `++version` (since #240, `assets::UpdateImage(image, rgba)`);
`image.destruct()` when done.
Used by: Sandbox (`CubeScene`, migrated in #235).

A runtime image uploads unfiltered (nearest, no mipmaps), as `UploadTexture` did; a file texture keeps its mipmaps and
bilinear filtering. A 2D UI texture (Farm's map and HUD, Sandbox's noise preview) is a runtime image too; its sampler is
the next entry.

### `Platform::SetTextureFilter` / `SetTextureWrap` / `GenerateTextureMipmaps` → a sampler as data (#240)

Old: `platform.SetTextureFilter(tex, linear)`, `platform.SetTextureWrap(tex, clamp)`, `platform.GenerateTextureMipmaps(tex)`
after `tex = platform.UploadTexture(w, h, rgba)`
New: for an image Asset, `assets::CreateImage(world, w, h, rgba, {.filter = ..., .wrap = ...})`, or write
`image.get_mut<assets::ImageData>().sampler` later (the drawing side uploads it afresh; no version bump). A 2D UI
texture is an image Asset too.
Used by: Farm (`farm_world_scene.cpp`: the map and HUD textures, `SetTextureFilter(t, false)` + `SetTextureWrap(t, true)`
becomes `{.filter = assets::TextureFilter::Nearest, .wrap = assets::TextureWrap::Clamp}`), Sandbox (`NoiseScene`,
migrated in #240).

`assets::TextureSampler` is `{filter, wrap}`: `TextureFilter::Nearest` (the default), `Linear`, or `Mipmapped` (a mip
chain, built at upload and rebuilt by `UpdateTexture`, sampled bilinear within the nearest level, as a file texture
is); `TextureWrap::Repeat` (the default) or `Clamp`. `SetTextureFilter(t, false)` and `SetTextureWrap(t, false)` were
the defaults, so drop them.

### `Platform::UploadDynamicMesh` / `UpdateDynamicMeshUVs` / `UpdateDynamicMeshColors` → `assets::CreateMesh` (#240)

Old: `const int h = platform.UploadDynamicMesh(vertices, indices, colors, uvs)`, `platform.UpdateDynamicMeshUVs(h, uvs)`,
`platform.UpdateDynamicMeshColors(h, colors)`, and the mesh unloaded when its `DynamicMesh` component went
New: `const flecs::entity mesh = assets::CreateMesh(world, {.positions = vertices, .indices = indices, .colors =
colors, .uvs = uvs})`, `assets::UpdateMeshUVs(mesh, uvs)`, `assets::UpdateMeshColors(mesh, colors)`, and
`mesh.destruct()` when done: a runtime mesh is its maker's to destroy.
Used by: Farm (`creature_system.cpp`, `farm_world_scene.cpp`, `upright_object_mesh_builder.cpp`), Sandbox
(`TranslucentScene`'s wall, migrated in #240).

Each update writes the mesh Asset's `assets::MeshData` and bumps its `version`; the drawing side rewrites its GPU copy
the next Frame. Positions and indices are fixed: a new shape is a new mesh (destroy the old one). The Asset knows its
bounds headless (`assets::MeshBounds`). Farm's builders that re-upload a mesh each rebuild now destroy the previous
Asset and create a new one.

### `GetAlbedoMap()` / `MutAlbedoMap()` in scripts → `e.GetAlbedo()` / `e.SetAlbedo(path)` (#235)

Old: `self.GetAlbedoMap().path`, `self.MutAlbedoMap().path = p`
New: `self.GetAlbedo()` returns the albedo's asset path (`""` for none); `self.SetAlbedo(p)` points it at `p`, and
`self.SetAlbedo("")` removes it. Both act on the entity's material source, as the old accessors did through
`RenderWith`.
Used by: Sandbox (`cube_jump.as`, migrated in #235).

### `assets::LoadMesh` → returns a mesh Asset entity (#215)

Old: `const int handle = assets::LoadMesh(world, path);` and `assets::Acquire`/`Release` with `AssetType::Mesh` or
`AssetType::Animation`
New: `const flecs::entity mesh = assets::LoadMesh(world, path);` (and `assets::LoadAnimationSet(world, path)`,
`assets::LoadShader(world, stages)`), used through an Asset Role pair. `Acquire` of those kinds now returns -1 and logs.
Used by: no game.

The mesh Asset holds the model's local bounds (`assets::MeshBounds`), the animation-set Asset its clips' names and
durations (`assets::AnimationClips`), both read on the CPU, so a headless world has them.

### `AddMeshPrimitive()` / `AddSkeletalAnimationSet()` in scripts → `e.SetMesh(path)` / `e.SetAnimationSet(path)` (#215)

Old: `e.AddMeshPrimitive().path = p`, `e.AddSkeletalAnimationSet().path = p`
New: `e.SetMesh(p)`, `e.SetAnimationSet(p)`; `""` removes the pair, and `e.GetMesh()` / `e.GetAnimationSet()` return the
path.
Used by: the scene equivalence test only.

### `Platform::SkeletalClipCount` / `SkeletalClipName` / `SkeletalClipDuration` → `assets::AnimationClips` (#215)

Old: `platform.SkeletalClipCount(set)`, `platform.SkeletalClipName(set, i)`, `platform.SkeletalClipDuration(set, i)`
New: `e.target<animation::UseAnimationSet>().get<assets::AnimationClips>().clips` (each `{name, duration}`)
Used by: no game.

### `engine/physics/gltf_geometry.hpp` → `engine/assets/gltf_geometry.hpp` (#215, #229)

Old: `#include "engine/physics/gltf_geometry.hpp"`, `physics::LoadGltfGeometry(path)`
New: `#include "engine/assets/assets.hpp"`, `assets::LoadGltfGeometry(path)`
Used by: no game.

### `assets::LoadSound` / `LoadMusic` → return a sound / music Asset entity; the int-handle registry is gone (#217)

Old: `const int handle = assets::LoadSound(world, path);` (and `LoadMusic`), `assets::Acquire` / `Get` / `Release` /
`RegisterAlias` / `Find` / `ClearFailedAssets`, `assets::RegisterPathAsset<T>`, `assets::RefCountedAsset`, and
`AssetRegistry::refCounts` / `failed` / `aliases`
New: `const flecs::entity sound = assets::LoadSound(world, path);` (and `assets::LoadMusic`), held by a pair:
`holder.add<audio::UseSound>(sound)`. The playback handle is `audio::SoundHandleOf(holder)` (`MusicHandleOf` for a
track), loaded once per Asset and freed with it. A game that kept a table of handles keeps a table of holder entities,
or of the handles read from them while the holders live. Nothing replaces the aliases: `audio::FindSound(world, name)`
names a level's sound effects.
Used by: Crabnado (`sfx.cpp`, out of the build).

A path that fails to load is tried once per Asset, not once per world: when the Asset's last pair goes, the next load of
the path tries the file again.

### `SoundEffect.path` / `Music.path` in scripts → `e.GetSound()` / `e.SetSound(path)`, `e.GetMusicTrack()` / `e.SetMusicTrack(path)` (#217)

Old: `self.GetSoundEffect().path`, `e.AddMusic().path = p`
New: `self.GetSound()` returns the sound's asset path (`""` for none); `e.SetSound(p)` points it at `p`, and
`e.SetSound("")` removes it. `GetMusicTrack` / `SetMusicTrack` do the same for a track. `Fire()` and the play options stay on
`SoundEffect`; `loop` and `volume` on `Music`.
Used by: Sandbox (`cube_jump.as`, migrated in #217).

### `GetAlbedo(e)` / `SetAlbedo(e, path)` and the other asset globals in scripts → methods on `Entity` (#236)

Old: `GetAlbedo(e)`, `SetAlbedo(e, path)`, and the same pair for `Mesh`, `AnimationSet`, `SurfaceShader`, `Sound`,
`Music`, `Font`, `PanelTexture`, `ImageTexture`, `ButtonTexture`, `ButtonIcon`
New: `e.GetAlbedo()`, `e.SetAlbedo(path)`, and so on. `Music` is `e.GetMusicTrack()` / `e.SetMusicTrack(path)`, since
`e.GetMusic()` is the `Music` component's getter.
Used by: Sandbox (`cube_jump.as`, migrated in #236). Only a script written between #235 and #236 has the old form.

`SetSurfaceShader` now acts on the entity's material, as `SetAlbedo` does, not on the entity it is given.

### `assets::UseTexture<Role>(e, path)` → `assets::UsePath<Role>(e, path)` (#236)

Old: `assets::UseTexture<render::Albedo>(e, path)`; `assets::Use<render::UseMesh>(e, assets::LoadMesh(world, path))`
New: `assets::UsePath<render::Albedo>(e, path)`; `assets::UsePath<render::UseMesh>(e, path)`. It works for every engine
role, since each names its own loader.
Used by: no game.

### `Platform::MeasureText` → `font::MeasureText` (#218)

Old: `platform->MeasureText(text, size)`
New: `font::MeasureText(world, font, text, size)`, with `font` the text's font Asset, or `{}` for the world's default
font; `font::FontOf(entity)` gives an entity's (its `UseFont`, else the default)
Used by: Crabnado (`arena_scene.cpp`, `title_logo.cpp`, `title_scene.cpp`, `wind.cpp`), Farm
(`worldgen_preview_scene.cpp`), Signal Room (`radio_systems.cpp`), Sandbox (`noise_scene.cpp`, migrated in #218).

Widths now come from the font's metrics on the CPU (stb_truetype), so a headless world measures real widths where it
measured 0. With no game font the default is the engine's own font (Inter). Text is drawn from the same metrics it is measured with. `title_logo.cpp`
and `wind.cpp` take a `Platform&`; give them the world (or the font Asset) to measure with.

### `Platform::SetTextFont` → `font::SetDefaultFont` (#218)

Old: `platform->SetTextFont(assets::ResolveAsset(world, constants::kUiFontPath))`
New: `font::SetDefaultFont(world, font::LoadFont(world, assets::ResolveAsset(world, constants::kUiFontPath)))`
Used by: Crabnado (`ui_theme.cpp`).

The font is an Asset (`font::FontMetrics`, `assets::AssetPath`) kept alive by the default-font pair; it returns no
`bool`, and a file that fails to load measures 0 and draws nothing (both log). One text can use a
font of its own instead: `label.add<font::UseFont>(font)`, or `"font": {"path": ...}` in level JSON.

### `Platform::DrawText` → the 2D list, in a font (#218, #219)

Old: `platform->DrawText(text, x, y, size, color)`
New: `world.get_mut<ui::UIDrawList>().PushText(text, x, y, size, color, font.id())`; leave the font out for the world's
default. The next entry covers the layer and the phase.
Used by: Farm (`worldgen_preview_scene.cpp`, `world_interaction_system.cpp`), Signal Room (`radio_systems.cpp`),
Sandbox (`lights_scene.cpp`, `raycast_scene.cpp`, migrated in #218 and #219).

### `Platform` 2D draws → push onto the 2D list, `ui::UIDrawList` (#219)

Old: `platform->DrawText(text, x, y, size, color, -1)`, `DrawRect`, `DrawRectLines`, `DrawCircle`, `DrawLine` (and the
rounded and textured draws) in an `ecs::OnUI` system
New: in the same `ecs::OnUI` system, `auto& list = world.get_mut<ui::UIDrawList>(); list.SetLayer(layer);` then
`list.PushText(text, x, y, size, color)` (in the world's default font; pass a font Asset's `.id()` for another),
`PushRect`, `PushRectLines`, `PushCircle`, `PushLine`
Used by: Farm (`world_interaction_system.cpp`'s hint HUD, `worldgen_preview_scene.cpp`), Signal Room
(`radio_systems.cpp`), Sandbox (`PathDebugDrawSystem`, migrated in #219).

The list is the Frame's only 2D list; the UI module draws it in the new `ecs::OnUIFlush` phase, after every `OnUI`
system, in `(layer, seq)` order. Pick the layer for where the old draw landed: a draw that ran before the UI drew over
3D and under the UI, so use `ui::kSceneOverlayLayer`; one that ran after it drew over the UI, so use
`ui::kDebugOverlayLayer` or a `z_index` above the UI it must cover. `-1` (raylib's built-in font) has no counterpart:
the default font is the engine's.

### `SceneBase::DrawUI(world, input)` → `DrawUI(world, input, list)` (#219)

Old: `void DrawUI(const flecs::world& world, const input::InputState& input) override`, calling `platform->Draw*`
New: `void DrawUI(const flecs::world& world, const input::InputState& input, ui::UIDrawList& list) override`, pushing
onto `list` (`list.PushText(...)`, `list.PushRect(...)`)
Used by: Farm (`worldgen_preview_scene.cpp`), Sandbox (`LightsScene`, `RaycastScene`, migrated in #219).

`list` arrives at `ui::kSceneOverlayLayer`, under every UI element, where the old direct draws landed.

Every push is stored for the frame, so a scene that draws a rect per cell of a large grid gets slower: Farm's worldgen
preview pushed up to a million and fell from 11 to 4 fps. Push one rect per run of equal cells, or bake the grid into an
image Asset.

### `ui::CreateButton(world, rect, label, on_click, texture)` → no texture parameter (#219)

Old: `ui::CreateButton(world, rect, label, on_click, texture)`
New: `ui::CreateButton(world, rect, label, on_click).add<ui::ButtonTexture>(texture)`, with `texture` an image Asset
(`assets::LoadTexture`)
Used by: no game.

### `UIDrawList::PushTexturedRect` takes an image Asset (#219)

Old: `list.PushTexturedRect(handle, rect, src, tint)`, with `handle` a `Platform::LoadTexture` handle
New: `list.PushTexturedRect(texture.id(), rect, src, tint)`, with `texture` an image Asset; its size is
`texture.get<assets::ImageData>()`'s `width` and `height`, not `Platform::TextureSize`
Used by: no game.

### `Image.texture` in scripts → `e.GetImageTexture()` / `e.SetImageTexture(path)` (#219)

Old: `self.GetImage().texture`, an `int` handle
New: `e.GetImageTexture()` returns the texture's asset path (`""` for none); `e.SetImageTexture(path)` points the Image
at the texture for `path`, or removes it for `""`. A Panel's and a Button's textures and a Button's icon have the same
pair: `GetPanelTexture` / `SetPanelTexture`, `GetButtonTexture` / `SetButtonTexture`, `GetButtonIcon` / `SetButtonIcon`.
Used by: no game script.

### `assets::LoadShader(world, stages)` → `assets::LoadSurfaceShader(world, path)` (#220)

Old: `assets::LoadShader(world, {{.type = "vertex", .path = "a.vs"}, {.type = "fragment", .path = "a.fs"}})`
New: `assets::LoadSurfaceShader(world, assets::ResolveAsset(world, "shaders/a.wgsl"))` for a material's own look, or
no shader at all for an engine look: set `Material.unlit` and `Material.alpha_cutoff` instead (see Shaders)
Used by: Sandbox (`TranslucentScene`, migrated in #220).

A Surface Shader is one WGSL file. `assets::ShaderSource`,
`platform::ShaderStage`, `Platform::LoadShader` / `UnloadShader` / `ShaderDirectory`, `DrawMaterial::shader` and the
render module's `ShaderCache` are gone, so a game can no longer draw with GLSL of its own.

### `Platform` drawing and GPU resource calls → removed; the Renderer draws the `RenderFrame` (#222)

Old: `Platform::BeginMode3D` / `EndMode3D`, `SetLighting`, `DrawCube` / `DrawSphere` / `DrawQuad` / `DrawCapsule` /
`DrawMesh` / `DrawSkinnedMesh` / `DrawDynamicMesh` / `DrawLine3D`, `SubmitBatch`, `PrimitiveMesh`, the 2D draws
(`DrawRect`, `DrawText`, `DrawTexturedRect`, `BeginScissor`, ...), and the GPU resource calls (`LoadMesh`,
`MeshBounds`, `UnloadMesh`, `LoadTexture`, `UploadTexture`, `UpdateTexture`, `UnloadTexture`, `TextureSize`,
`LoadFont`, `UnloadFont`, `LoadSkeletalAnimationSet`, `UnloadSkeletalAnimationSet`, `UploadDynamicMesh`,
`UpdateDynamicMeshUVs`, `UpdateDynamicMeshColors`, `UnloadDynamicMesh`)
New: nothing to call. Make the entity drawable (shape or `UseMesh`, `Material`, `Translucent`), push 3D lines onto
`render::LineQueue` and 2D onto `ui::UIDrawList`; extraction fills `render::RenderFrame` and App hands it to
`render::Renderer::Render` once per Frame. The Renderer loads, uploads and frees every Asset itself, from
`RenderFrame::assets`.
Used by: no game in the build. A test that faked these calls asserts on `RenderFrame` instead, or hands it to a
recording Renderer (`tests/support/recording_renderer.hpp`).

### `Platform::BeginFrame(clear_color)` → no clear color (#222)

Old: `platform->BeginFrame(world.get<render::RenderFrame>().settings.clear_color)`
New: no color argument (the signature changed again in #225, below); the Renderer clears the Canvas to `RenderFrame::settings.clear_color`.
Used by: App only.

### `Platform::DrawDebugUi` → `IDebugUiBackend::FinishFrame` and `RenderFrame::debug_ui` (#222)

Old: the `DebugUiDraw` system called `platform->DrawDebugUi()` in `OnDebugUI`
New: `DebugUiFinish` sets `RenderFrame::debug_ui = debug::GetDebugUi(world).FinishFrame()`, and the Renderer draws it last.
Used by: the debug module only.

### `UIRenderDrawList` → `UIExtractDrawList`; `Render3DBegin` and the draw systems → extraction (#222)

Old: systems a test ran by name: `UIRenderDrawList`, `Render3DBegin`, `RenderLightingUpload`, `RenderCubes`,
`RenderSpheres`, `RenderQuads`, `RenderCapsules`, `RenderMeshes`, `RenderSkinnedMeshes`, `RenderDynamicMeshes`,
`Render3DLines`, `Render3DFlush`, `Render3DTranslucent`, `Render3DEnd`, `SyncTextureCache`, `SyncMeshCache`,
`SyncAnimationSetCache`, `SyncFontCache`, `SyncDynamicMeshCache`
New: `UIExtractDrawList` moves the 2D list into `RenderFrame::canvas`; `ExtractLines` moves the `LineQueue` into
`RenderFrame::lines`; the rest are gone. Run whole Frames and read the `RenderFrame`.
Used by: no game in the build.

### Render headers and namespaces (#222)

Old: `engine/render/render_queue.hpp`, `engine/render/translucent_pass.hpp` (`SortBackToFront`, `TranslucentDraw`),
`engine/platform/light_clusters.hpp`, `engine/platform/render_batch.hpp`, `platform::kClipNear` / `kClipFar`,
`platform::DrawMaterial`, `platform::RenderCommand`
New: `engine/render/line_queue.hpp` (`Line3D`, `LineQueue`) and `engine/render/frustum.hpp` (`Frustum`);
`render::SplitDrawPasses` (`render_passes.hpp`) sorts the translucent items; `engine/render/light_clusters.hpp` and
`engine/render/render_batch.hpp` in namespace `render`, as are `render::kClipNear` / `kClipFar` (`render_frame.hpp`),
`render::DrawMaterial` and `render::RenderCommand`. `engine/render/render.hpp` includes the first two.
Used by: no game in the build.

### `Platform::WriteSave` / `ReadSave` / `HasSave` / `DeleteSave` / `ListSaves` → `save::Write` / `Read` / `Has` / `Delete` / `List` (#224)

Old: `world.get<platform::PlatformRef>().ptr->WriteSave(name, data)` (and `ReadSave(name)`, `HasSave(name)`,
`DeleteSave(name)`, `ListSaves()`)
New: `engine::save::Write(world, name, data)`, `save::Read(world, name)`, `save::Has(world, name)`,
`save::Delete(world, name)`, `save::List(world)`, from `engine/save/save.hpp`
Used by: Crabnado (settings), Farm (slots), Football (high score).

Same slots, same files, same `localStorage` keys, so existing saves still load. The world needs the save module
(`GetModuleRegistry().Import(world, {"save"})`, or `"settings"`, which imports it); without it every call saves
nowhere.

### `HeadlessPlatform(assetDirectory, saveDirectory)`, `kNoSaves`, `SaveDirectory()` → `save::SetBackend` (#224)

Old: `HeadlessPlatform(".", dir)` for saves in `dir`; `HeadlessPlatform(".", HeadlessPlatform::kNoSaves)` for none;
the one-argument form saved to `<exe dir>/saves`
New: a headless world saves nowhere. For files in `dir`:
`save::SetBackend(world, std::make_unique<save::FileSaveStore>(dir))` (`engine/save/file/file_save_store.hpp`)
Used by: no game; a game's headless test that reads back a save sets a backend now.

A headless world now saves nowhere by default; a server that shared the desktop game's slots sets
`FileSaveStore(save::DefaultSaveDirectory())` itself.

### `platform::FileSaveStore`, `IsValidSaveName`, `DefaultSaveDirectory` → `engine::save::` (#224)

Old: `engine/platform/file_save_store.hpp`, namespace `engine::platform`
New: `engine/save/file/file_save_store.hpp` (`FileSaveStore`, `DefaultSaveDirectory`) and `engine/save/save.hpp`
(`IsValidSaveName`), namespace `engine::save`. `FileSaveStore` is an `ISaveBackend`; it no longer checks slot names,
which the `save::` functions do.
Used by: no game in the build.

### `Platform` input queries → `InputState`, or `InputSample` for the ungated values (#225)

Old: `platform->MousePosition()`, `MouseDelta()`, `MouseDeltaRaw()`, `MouseWheel()`, `IsMouseButtonDown(button)`,
`MouseDown(MouseButton)`, `MousePressed(MouseButton)`, `MouseReleased(MouseButton)`, `IsKeyDown(key)`,
`IsKeyPressedRepeat(key)`, `CharInput()`, `TextInput()`, and the `platform::MouseButton` enum
New: `world.get<input::InputState>()`: `mouse.window_position`, `mouse.relative`, `mouse.raw_relative`, `mouse.scroll`,
`mouse.left` / `right` / `middle` (`.state`, `.pressed`), `IsKeyDown(key)`, `WasKeyPressedOrRepeated(key)`; and
`world.get<input::TypedText>().text`
Used by: no game.

`InputState` withholds input the UI or the debug UI captured, which the `Platform` calls did not. The values as the
window read them are in `world.get<input::InputSample>()`. There is no released flag: compare `.state` with the last
Frame's.

### `Platform::SetCursorLocked` / `IsCursorLocked` → `input::CursorLock` and `InputSample::cursor_locked` (#225)

Old: `platform->SetCursorLocked(true)`, `platform->IsCursorLocked()`
New: `world.set<input::CursorLock>({.wanted = true})`, `world.get<input::InputSample>().cursor_locked`; in a script
`SetCursorLock(true)`, `IsCursorLocked()`
Used by: no game.

The window applies the request at its next poll, so the sample reports the lock a Frame later. While `wanted` stays true,
a lock the browser dropped (Esc) is asked for again on the next mouse press, so a game that opens a menu when the lock
goes sets `wanted` to false. A headless world never reports a lock; it used to echo the request.

### A test `HeadlessPlatform` that overrides input calls → write the `InputSample` (#225)

Old: a `HeadlessPlatform` subclass overriding `MousePosition()`, `IsKeyDown(key)`, ...
New: `world.get_mut<input::InputSample>()` before each `fixed_step::RunFrame`: `.position`, `.left_down`,
`.keys_down.set(KeyCode::W)`, `.key_presses`, `.text`, `.cursor_locked`
Used by: no game. `KeyOverride` (and `test_support::EngineWorld::Hold` / `Tap`) still hold keys by name.

### `Platform::BeginFrame()` → returns the `InputSample` (#225; gone in #226, below)

Old: `void BeginFrame()`
New: `input::InputSample BeginFrame(const input::CursorLock&)`; App stores the result as the `InputSample` singleton.
Used by: App only. A `Platform` subclass that overrides `BeginFrame` returns `{}` for no input.

### `Platform::Width` / `Height` → `window::Canvas` (#226)

Old: `world.get<platform::PlatformRef>().ptr->Width()`, `Height()`
New: `world.get<window::Canvas>().width`, `.height`; in a script `GetCanvas().width`
Used by: Crabnado, Farm, Football, Signal Room.

### `Platform::DeltaTime` / `Time` / `Fps` → `window::FrameClock` (#226)

Old: `platform->DeltaTime()`, `platform->Time()`, `platform->Fps()`
New: `world.get<window::FrameClock>()`: `.dt`, `.time`, `.fps`; in a script `GetFrameClock()`
Used by: Crabnado.

A system still times itself with `it.delta_time()`. A headless world's `time` now advances 1/60 s for each `App::Tick`;
it used to stay 0. Its `fps` reads 60, not 0.

### `Platform::AssetDirectory` → `assets::ResolveAsset`, or `window::AssetRoot` (#226)

Old: `platform->AssetDirectory() + "/levels/x.json"`
New: `assets::ResolveAsset(world, "levels/x.json")`, or `world.get<window::AssetRoot>().path` for the directory itself
Used by: Crabnado, Farm, Football.

### `Platform::SetFullscreen` / `IsFullscreen` → `window::WindowSettings::fullscreen` (#226)

Old: `platform->SetFullscreen(on)`, `platform->IsFullscreen()`
New: `world.get_mut<window::WindowSettings>().fullscreen = on`; in a script `SetFullscreen(on)`
Used by: Crabnado.

The window applies it at its next poll. The field holds what was asked for, so it stays true after a browser's Esc
leaves fullscreen. Fullscreen now works in a browser, where the old call threw; a saved setting takes effect at the
first click.

### `Platform::SetFrameRate`, `platform::FrameRate`, `FrameRateMode` → `window::WindowSettings::frame_rate` (#226)

Old: `platform->SetFrameRate({.mode = platform::FrameRateMode::Uncapped})`
New: `world.get_mut<window::WindowSettings>().frame_rate = {.mode = window::FrameRateMode::Uncapped}`
Used by: no game.

### `Platform::HasWindow` → `render::RendererRef` (#226)

Old: `platform->HasWindow()`
New: `world.get<render::RendererRef>().ptr != nullptr`, true when something draws the world
Used by: no game.

`EngineContext::SetRenderer` must come before the import of a module that asks. `RunApp` does it in that order.

### `Platform::Init` / `ShouldClose` / `Shutdown` / `BeginFrame` / `EndFrame` → the Window, through `RunApp` (#226)

Old: a hand-written `main` that called them
New: `engine::RunApp`. To quit, `world.set<window::QuitRequest>({.wanted = true})`; in a script `SetQuit(true)`. To save
or confirm when the player closes the window, observe `window::CloseRequested` (`src/engine/window/README.md`).
Used by: no game; all start through `RunApp`.

### `EngineContext(platform)` → `EngineContext(window)`; `HeadlessPlatform(assetDirectory)` → `window::Window(assetDirectory)` (#226)

Old: `EngineContext{std::make_unique<platform::HeadlessPlatform>(assets)}`
New: `EngineContext{std::make_unique<window::Window>(assets)}`, or `EngineContext{}` for the asset directory `.`
Used by: Crabnado, Farm and Signal Room (tests).

A test's recording `HeadlessPlatform` (audio) becomes an `audio::IAudioBackend` (#228, below). A subclass that
overrode `Width`, `SetFullscreen` or `BeginFrame` becomes a `window::Window` subclass overriding `Poll`.

### `Platform::GetDebugUi` → `debug::GetDebugUi(world)` (#227)

Old: `auto& ui = world.get<platform::PlatformRef>().ptr->GetDebugUi();`
New: `auto& ui = debug::GetDebugUi(world);` (`it.stage()` in a system), from `engine/debug/debug.hpp`
Used by: Crabnado (`arena_scene.cpp`), Signal Room (`room_panel.cpp`, `shift_panel.cpp`).

The widgets are unchanged. A headless world still gets a debug UI whose panels never open.

### `platform::DebugUi` → `debug::IDebugUiBackend` (#227)

Old: `platform::DebugUi`, from `engine/platform/debug_ui.hpp`
New: `debug::IDebugUiBackend`, from `engine/debug/debug.hpp`, in a helper's signature or a `window::Window::Poll` override
Used by: no game names the type.

A test that needs a panel open sets its own subclass: `debug::SetBackend(world, std::make_unique<MyDebugUi>())`.

### `Platform::PlaySound` / `SetSoundPitch` / `SetSoundVolume` → `audio::PlaySound` (#228)

Old: `platform.SetSoundPitch(handle, p); platform.SetSoundVolume(handle, v); platform.PlaySound(handle);`
New: `audio::PlaySound(world, handle, {.pitch = p, .volume = v});`, from `engine/audio/audio.hpp`
Used by: Crabnado (`sfx.cpp`, `settings.cpp`).

A volume meant to last, like Crabnado's `ApplySfxVolume` setting every handle from the player's settings, is the mix
instead: `world.get_mut<audio::AudioMix>().effects_gain = SfxGain(settings);`. It covers UI clicks too.

Pitch and volume belong to the one play: the next play without them is back at 1. `volume` is scaled by
`AudioMix::effects_gain`, which `Platform::PlaySound` ignored. `min_gap` and `pitch_spread` go in the same options; the
spread is now drawn around `pitch`. Scripts get `PlaySound(handle, pitch, volume)`.

### `Platform::LoadSound` / `UnloadSound`, and the music calls → `audio::SoundEffect` and `audio::Music` (#228)

Old: `platform.LoadSound(path)`, `LoadMusic`, `PlayMusic`, `StopMusic`, `UpdateMusic`, `SetMusicVolume`, `UnloadMusic`,
`UnloadSound`
New: `e.set<audio::SoundEffect>({}).add<audio::UseSound>(assets::LoadSound(world, path))` and
`audio::SoundHandleOf(e)` for a handle; `e.set<audio::Music>({.loop = true, .volume = v}).add<audio::UseMusic>(
assets::LoadMusic(world, path))` for a track
Used by: no game.

The file is freed with the last pair naming it, and the backend feeds a playing track. Removing `Music` stops
its track.

### `Platform::StartSynth(source)` / `StopSynth()` → `audio::StartSynth(world, source)` / `audio::StopSynth(world)` (#228)

Old: `world.get<platform::PlatformRef>().ptr->StartSynth(voice.get());`
New: `audio::StartSynth(world, *voice);`, a reference instead of a pointer
Used by: Sandbox (`SynthScene`, migrated in #228).

### A test `HeadlessPlatform` that records audio calls → an `audio::IAudioBackend` (#228)

Old: `class Recording : public platform::HeadlessPlatform {...}`, `EngineContext{nullptr, std::make_unique<Recording>()}`
New: `class Recording : public audio::IAudioBackend {...}` with the same overrides (`StartSynth` takes a
`SynthSource&`), `EngineContext ctx;` then `audio::SetBackend(*ctx.GetWorld(), std::make_unique<Recording>());` before
anything loads a sound
Used by: the engine's own tests.

A headless world is silent with no setup, so a test that doesn't check audio sets nothing.

### `audio::RaylibAudio` → `audio::MiniaudioAudio`; `IAudioBackend::UpdateMusic` → removed (#230)

Old: `std::make_unique<audio::RaylibAudio>()`, and an `UpdateMusic` override in a test's `IAudioBackend`
New: `std::make_unique<audio::MiniaudioAudio>()`, from `engine/audio/miniaudio/miniaudio_audio.hpp`; delete the override
Used by: no game. `RunApp` installs the backend.

Sounds keep their levels, pitches and timing. Four things differ:

- Only WAV and Ogg Vorbis files play. raylib also read MP3, QOA, XM and MOD; convert such a file.
- A sound file that can't be read has the handle -1, like a track, so `audio::PlaySound` returns false for it.
- On the web, the synth and sounds pause with the music while the page is hidden.
- raylib's own audio calls (`InitAudioDevice`, `::PlaySound`) don't link. A game in its own repository, with its own
  `vcpkg.json`, adds `miniaudio` to it.

### `Platform`, `HeadlessPlatform`, `PlatformRef`, `EngineContext::GetPlatform` → removed (#229)

Old: `world.get<platform::PlatformRef>().ptr->...`, a `platform::Platform&` parameter, `EngineContext{window, platform}`
New: each call's own entry in this guide; a helper that took a `Platform&` takes the `flecs::world`; `EngineContext{window}`
Used by: Crabnado, Farm, Football, Signal Room.

A headless world needs no setup: each module installs its own null backend.

### `engine/platform/` → `engine/assets/` and `engine/render/` (#229)

Old: `platform::TextureFilter` / `TextureWrap` / `TextureSampler`, `platform::LoadGltfGeometry` / `LoadGltfClips` /
`LoadGltfDoubleSidedMaterials`, `platform::DecodeImageFile`, `platform::LoadShaderSource`
New: the same names in `assets::` (`engine/assets/assets.hpp`), and `render::LoadShaderSource`
(`engine/render/shader_source.hpp`)
Used by: Sandbox (`NoiseScene`, migrated in #229).

### `render::LoadShaderSource` → `gfx::ShaderSource` (#287, #301)

Old: `render::LoadShaderSource(path, header)` from `engine/render/shader_source.hpp`, which read a GLSL file (from #287 to
#301 it was `gfx::LoadShaderSource`)
New: `gfx::ShaderSource source; source.AppendFile(path);`, then `source.Text()`, from
`engine/gfx/shaders/shader_source.hpp`, for WGSL
Used by: none outside the engine.

It splices generated text and files and names each line's file and
line, which is how a WGSL compile error reports `file:line`.

### `assets::LoadGltfGeometry` / `LoadGltfClips` → the mesh and animation-set Assets (#290)

Old: `assets::LoadGltfGeometry(path)` (`positions`, `indices`), `assets::LoadGltfClips(path)`
New: `assets::LoadMesh(world, path).get<assets::MeshAsset>()` (`positions`, `indices` and the other streams),
`assets::LoadAnimationSet(world, path).get<assets::AnimationClips>()`; or, with no world, `assets::ImportGltfModel(path)` /
`ImportGltfClips(path)` from `engine/assets/gltf_importer.hpp`
Used by: none outside the engine.

A skinned node's own transform is no longer baked into its vertices (glTF ignores it), and clip names are no longer cut
to 31 characters. `assets::LoadGltfDoubleSidedMaterials` is gone: a part's `render::Material::double_sided` says it.

### raylib, GLFW and rlImGui → removed; the engine draws with WebGPU and opens its window with SDL3 (#301)

Old: any direct `raylib.h`, `rlgl.h` or GLFW call; `render::RaylibRenderer`, `window::RaylibWindow`; linking `raylib` or
`glfw` through the engine
New: the engine's own calls (`RenderFrame` data, `window::WindowSettings`, `InputState`); `RunApp` installs
`render::WebGpuRenderer` and `window::SdlWindow`
Used by: no game. Crabnado's credits named the libraries.

What a player or author sees change:

- Text in the default font is drawn in Inter, exactly as wide as `font::MeasureText` says.
- No planar shadows. The sun casts shadow maps onto every lit surface instead; see "Planar sun shadows → shadow maps".
- The web build needs a browser with WebGPU. The page says so in one sentence when it can't run.
- The 3D view and the UI draw at the window's real pixels, letterboxed, not in a scaled 1280 x 720 image.

### Planar sun shadows → shadow maps (#343)

Old: the sun's shadows fell only on a flat ground at `shadow_ground_y`, in `shadow_color`, and only from what the camera saw
New: they fall on every lit surface within `shadow_distance` of the camera (80 m unless set), from everything whose
`Material.cast_shadow` is on
Used by: every game with a `DirectionalLight`.

Nothing to change in code. Look at each level: walls and characters now receive shadows, a ground that only faked one
may want `"cast_shadow": false` on what is above it, and `unlit` surfaces show none. With several `DirectionalLight`s
the one with the lowest entity id shades and casts (it was the first extracted), and only its `casts_shadows` counts.

### `DirectionalLight::shadow_ground_y` and `shadow_color` → removed; `shadow_distance` (#344)

Old: `.shadow_ground_y = 0.0F, .shadow_color = {8, 10, 14, 115}`; in scripts `light.shadow_ground_y = 0.0f;`
New: delete them. `.shadow_distance = 40.0F` (new, default 80 m) sets how far from the camera shadows reach
Used by: no game's code; levels, see "JSON fields".

A shorter distance gives sharper shadows. Set it to about how far the camera can see ground: a small arena wants less.

### `RenderSettings::shadow_cascades` and `shadow_map_size` → new (#344)

Old: none
New: `{"shadow_cascades": 4, "shadow_map_size": 2048}` in the game's `config/render.json`, both optional
Used by: Sandbox (`shadow_cascades`).

Nothing to change: the defaults are 4 cascades of 2048 texels a side, 1024 on the web. Lower either one if shadows cost
a game too much.

### `RenderSettings::shadow_atlas_size` and `max_shadowed_lights` → new (#357)

Old: none
New: `{"shadow_atlas_size": 4096, "max_shadowed_lights": 8}` in the game's `config/render.json`, both optional
Used by: no game.

Nothing to change: they cost nothing until a `SpotLight` or `PointLight` has `casts_shadows` on.
Then the atlas takes 64 MB, or 16 MB on
the web, where the default is 2048.

### `RenderSettings::depth_prepass` → new (#354)

Old: none
New: `{"depth_prepass": true}` in the game's `config/render.json`, optional
Used by: no game.

Nothing to change: it's off by default. The picture is the same either way; try it where costly surfaces hide each other,
and compare the rows of the GPU Timings panel.

### Lighting is linear and unclamped, with a tone curve → every lit surface looks different (#346)

Old: colors were lit as sRGB-encoded values, and anything past white was cut off at white
New: colors are converted to linear light, lights add up without a limit, and a tone curve brings the sum to the screen
Used by: every game with a 3D scene.

Nothing to change in code. The same light numbers give a different picture: shadowed and ambient-only sides are
brighter, falloff is wider and softer, light colors tint more strongly, and overlapping lights no longer burn to flat white.
Retune light intensities, the ambient and the level's `exposure` in the game's data; there is no switch back. Unlit
opaque colors, 3D lines, the clear color, the 2D list and the UI are exactly as before.

### `Translucent` surfaces and see-through 3D lines → blend as light (#346)

Old: source and background mixed as sRGB-encoded values
New: they mix as linear light, before the tone curve
Used by: Crabnado, Farm (its occluder fade), Sandbox.

The same alpha now lets a bright surface cover more, most of all an unlit one near white, which can look almost solid
at half alpha. Lower the alpha, or the color a little below white, until it reads right.

### `Material.color` times an albedo map or vertex colors → multiplied as light (#346)

Old: the sRGB-encoded values were multiplied, unlit surfaces included
New: they are multiplied as linear light
Used by: Farm and any tinted sprite sheet, tilemap or model.

A tint or a vertex shade over a texture shifts slightly: mid-gray (128) over a mid-gray texel gave 64, and now gives 61.
White times anything, and a color alone, are exact. File textures seen from afar keep the brightness they have up close
instead of darkening, since their mips average light.

### Phong lighting → physically based, with metallic and roughness (#348)

Old: every lit surface had the same highlight, set by the directional light
New: each material's `metallic` and `roughness` shape its highlights, from the sun and the point lights alike
Used by: every game with a 3D scene.

Nothing to change in code. A matte surface keeps its brightness: intensity 1 still shows a white surface facing the
light as 1. Highlights differ: at the default roughness of 0.6 they are wider, and strongest at grazing angles. Set
`roughness` nearer 1 for a flat look, or lower for a shiny one. A `metallic` surface shows its
highlights and what it reflects of the environment (#351).

### `render::AmbientLight` → removed when its scene is left (#346); now `render::Environment` (#350)

Old: it stayed in the world until something removed it, so the next scene inherited it
New: leaving a scene removes it, and `PostProcess`; the next scene sets its own or gets the defaults
Used by: Crabnado, Farm (both set it in `Load`, so nothing changes). Sandbox's scenes dropped their own removal.

Set it in the scene's `Load()` or its level, not once at start-up.

### `render::AmbientLight` → `render::Environment` (#350)

Old: `world.set<render::AmbientLight>({.color = c, .intensity = 0.5F})`
New: `world.set<render::Environment>(render::Environment::Constant(c, 0.5F))`
Used by: Crabnado, Farm, Sandbox (all migrated in #350).

The same color from every side looks exactly as before. For a gradient, set `sky`, `horizon` and `ground` apart. A world that sets
none keeps the old default. Scripts and the Flecs tools name the component `Environment` too, and its `color` is now those
three fields.

### `"ambient_light"` in a level's `"singletons"` → `"environment"` (#350)

Old: `"ambient_light": {"color": [90, 105, 130, 255], "intensity": 0.35}`
New: `"environment": {"sky": [90, 105, 130, 255], "horizon": [90, 105, 130, 255], "ground": [90, 105, 130, 255], "intensity": 0.35}`
Used by: Sandbox, Signal Room (both migrated in #350).

The old key only logs `Unknown singleton`, and the level gets the default light. A color left out gets the default color, so
give all three.

### Surfaces reflect the `Environment` → small changes everywhere, large ones on metals (#351)

Old: the environment lit diffuse surfaces only, so a metal was black away from its highlights
New: every lit surface reflects it, sharply at a low `roughness` and blurred at a high one
Used by: every game with a 3D scene.

Nothing to change in code. Non-metals change little: dark colors and grazing angles get a slightly paler sheen, and
white is as bright as before. For less of it, raise `roughness`. Changing an `Environment`'s colors or `rotation`
every Frame refilters the reflections every Frame; changing its `intensity` is free.

### `Environment` from an `.hdr` image, and as the background → new, off by default (#352)

Old: a gradient only, and always the clear color behind the scene
New: `"environment": {"image": "textures/sky.hdr", "rotation": 1.5, "draw_background": true}`
Used by: no game.

Nothing to change. An `.hdr` decodes into `assets::ImageData::light` with `rgba` empty, so code that reads `rgba` must
check its size. As a material's or UI element's texture it logs one error and draws untextured.

### Each game's lighting → a retune, best done once after phase 4 (#355)

Old: light numbers chosen for the raylib renderer
New: the starting points below. The exposures and Farm's bloom were tried on the running games against their raylib shots
Used by: Crabnado, Signal Room, Farm. Football is all 2D and looks the same.

- **Crabnado, title**: sand and sea are dimmer. `PostProcess::exposure` 0.5 brings the sea back. The sand stays more
  orange, since its yellow came from clipping: change its color if you want that.
- **Crabnado, arena**: the sea is a little darker and grayer, and the rocks lost their highlight. `exposure` 0.35, and try a
  `roughness` under 0.6 on the rocks. The rain and the fence now glow; lower `bloom` if that's too much.
- **Signal Room**: the room is about 10% darker. `"post_process": {"exposure": 0.3}` in `bunker.layout.json`'s `"singletons"`
  matches the old floor and desks. Furniture now shadows other furniture, which needs no change.
- **Farm, world**: `bloom` lifts the black parts of the ruins to dark gray. `PostProcess::bloom` 0 brings back the old colors.

Where shadows look black, give the `Environment` a higher `intensity` and a bluer `sky`, as Sandbox's
`translucent_demo.level.json` does.

### Building a game in its own repository: `ENGINE_RENDERER`, the `*-webgpu` presets and the wasm triplet → removed (#301)

Old: `-DENGINE_RENDERER=webgpu` with `VCPKG_MANIFEST_FEATURES=webgpu`; `raylib` and `glfw3` in the game's `vcpkg.json`;
`VCPKG_OVERLAY_TRIPLETS` pointing at the framework's `triplets/` for its `wasm32-emscripten`
New: no option and no feature: `desktop`, `desktop-test` and `wasm` build WebGPU. The game's `vcpkg.json` drops `raylib`
and `glfw3` and copies our `dawn`, `sdl3`, `dbus` and `imgui` entries, with the framework's `vcpkg-ports/` under
`overlay-ports` (imgui, which keeps Dawn trimmed) and its `triplets/` under `overlay-triplets` (Dawn, Release only)
Used by: no game in this repository.

A custom web shell (`SHELL_FILE`) drops its WebGL 2 check: `tools/wasm_webgpu.js`, now linked into every page, checks for
WebGPU and reports through `Module.setStatus`. `Module.drawsWithWebGpu` is gone.

### `assets::DecodeImageBytes(bytes, extension)` → `DecodeImageBytes(bytes)` (#301)

Old: `assets::DecodeImageBytes(bytes, ".png")`
New: `assets::DecodeImageBytes(bytes)`: the type is told by the bytes
Used by: no game.

Images are PNG, JPEG, BMP, TGA, GIF (its first frame) or Radiance `.hdr` (for an `Environment`). raylib also read QOI and DDS; convert such a file.

### `render::DrawProjection`, `render_batch.hpp`, `DrawPasses::direct` / `batched` → `ReversedZProjection`, `DrawPasses::opaque` (#301)

Old: a `Renderer` of a game's or test's own reading `passes.direct` and `passes.batched`
New: `passes.opaque`, every opaque item in Frame order. A posed model is culled by its bounds like any other item.
Used by: the engine's own tests.

## Components

Components, singletons and tags a game adds, sets or queries.

### `OcclusionFade`, `TransparentPass` → removed (#232)

Old: `world.set<render::OcclusionFade>({...})` and `.add<render::TransparentPass>()` on a cutout `DynamicMesh`
New: `.add<render::Translucent>()` with the opacity in the vertex alpha or `Material.color`, for an object that is
always see-through. There is no screen-space hole or ghost draw any more.
Used by: Sandbox (`TranslucentScene`'s wall, migrated in #232).

### `AlbedoMap` → the `(render::Albedo, texture)` pair (#235)

Old: `e.set<render::AlbedoMap>({.path = path})`, `e.has<render::AlbedoMap>()`, `e.get<render::AlbedoMap>().handle`
New: `e.add<render::Albedo>(assets::LoadTexture(world, path))` (or `assets::UsePath<render::Albedo>(e, path)`, which
also removes it for an empty path), `e.has<render::Albedo>(flecs::Wildcard)`, `e.target<render::Albedo>()`
Used by: Sandbox (`TranslucentScene`, `CubeScene`, migrated in #235).

The texture is an Asset entity holding its pixels (`assets::ImageData`, with the real width and height even headless)
and its `assets::AssetPath`. A prefab's pair is inherited by its instances. `NormalMap`, `OrmMap` and `EmissiveMap` are
the other texture roles, drawn since #349. The level JSON field `"albedo": {"path": ...}` is unchanged.

### `MeshPrimitive` → the `(render::UseMesh, mesh)` pair (#215)

Old: `e.set<render::MeshPrimitive>({.path = path})`, `e.has<render::MeshPrimitive>()`,
`e.get<render::MeshPrimitive>().handle`
New: `e.add<render::UseMesh>(assets::LoadMesh(world, path))` (or `assets::Use<render::UseMesh>(e, mesh)`, which removes
it for an invalid entity), `e.has<render::UseMesh>(flecs::Wildcard)`, `e.target<render::UseMesh>()`
Used by: no game in C++; level JSON's `"mesh": {"path": ...}` is unchanged.

A runtime model handle on `MeshPrimitive{.path = "", .handle = h}` has no replacement; a runtime mesh is a
`DynamicMesh` until #240 makes it an Asset (next entry). A prefab's pair is inherited by its instances.

### `DynamicMesh` → the `(render::UseMesh, mesh)` pair on a runtime mesh Asset (#240)

Old: `e.set<render::DynamicMesh>({.handle = h})`, `e.get<render::DynamicMesh>().handle`, and a query or system term on
`render::DynamicMesh`
New: `e.add<render::UseMesh>(mesh)` with `mesh` from `assets::CreateMesh`; `e.target<render::UseMesh>()`, and a term
`.with<render::UseMesh>(flecs::Wildcard)` (read the mesh as the pair's target, its data as
`mesh.get<assets::MeshData>()`)
Used by: Farm (`creature_system.cpp`, `farm_world_scene.cpp`, `upright_object_mesh_builder.cpp`), Sandbox
(`TranslucentScene`, migrated in #240).

Removing the pair no longer frees the GPU mesh; destroying the mesh Asset does, and removes every pair targeting it.
`Translucent` works on it as before. A tilemap's baked grid is a runtime mesh Asset the tilemap owns, so a game
reading `render::DynamicMesh` off a tilemap reads `render::UseMesh` instead; `tilemap::TilemapMeshData` is gone.

### `SkeletalAnimationSet` → the `(animation::UseAnimationSet, set)` pair (#215)

Old: `e.set<animation::SkeletalAnimationSet>({.path = path})`
New: `e.add<animation::UseAnimationSet>(assets::LoadAnimationSet(world, path))`
Used by: no game in C++; level JSON's `"skeletal_animation_set": {"path": ...}` is unchanged.

`BindSkeletalClips` binds a player from the Asset's clips, so it binds headless too. A clip's `clip_duration` is now the
file's last keyframe time, which can be up to one 17 ms frame shorter than raylib's frame count gave.

### `ShaderMap` → the `(render::UseShader, shader)` pair (#215)

Old: `e.set<render::ShaderMap>({.stages = {{.type = "vertex", .path = "a.vs"}, ...}})`
New: `e.add<render::UseShader>(assets::LoadShader(world, {{.type = "vertex", .path = "a.vs"}, ...}))`
Used by: Sandbox (`TranslucentScene`, migrated in #215); level JSON's `"shader": {"stages": [...]}` is unchanged.

The pair sits on the material entity like the texture roles and is inherited through `IsA`; `ShaderMap` was read from
the entity itself only. #220 makes its target a Surface Shader file and replaces the named GLSL shaders with
`Material` fields: see `assets::LoadSurfaceShader` under Calls and the Shaders section.

### `SoundEffect::path` / `handle`, `Music::path` / `handle` → the `(audio::UseSound, sound)` / `(audio::UseMusic, music)` pairs (#217)

Old: `e.set<audio::SoundEffect>({.path = path})`, `sfx.handle`; `e.set<audio::Music>({.path = path, .loop = true})`,
`music.handle`
New: `e.set<audio::SoundEffect>({}).add<audio::UseSound>(assets::LoadSound(world, path))`, `audio::SoundHandleOf(e)`;
`e.set<audio::Music>({.loop = true}).add<audio::UseMusic>(assets::LoadMusic(world, path))`, `audio::MusicHandleOf(e)`
Used by: Crabnado's `Music` (`title_scene.cpp`, `arena_scene.cpp`; out of the build). UI buttons were migrated in #217.
Level JSON's `"sound_effect"` and `"music"` fields are unchanged.

Pointing an entity's `UseMusic` at another track restarts playback from the start of the new track.

A `SoundEffect` with no path and a handle of its own is gone: point the pair at a path Asset instead. Removing `Music`
stops its track; the track is freed when the last pair on it goes.

### `Panel::texture`, `Image::texture`, `Button::texture`, `Button::icon.texture` → texture Asset Role pairs (#219)

Old: `ui::Panel{.texture = handle}`, `ui::Image{.texture = handle}`, `ui::Button{.texture = handle}`,
`button.icon.texture = handle`, with `handle` from `Platform::LoadTexture` or `UploadTexture`
New: `e.add<ui::PanelTexture>(texture)`, `e.add<ui::ImageTexture>(texture)`, `e.add<ui::ButtonTexture>(texture)`,
`e.add<ui::ButtonIcon>(texture)`, with `texture` an image Asset (`assets::LoadTexture(world, path)` or
`assets::CreateImage`); or `assets::UsePath<ui::PanelTexture>(e, path)`, which removes it for an empty path
Used by: Crabnado (`arena_scene.cpp`, `story_comic.cpp`, `upgrades.cpp`'s `icon_texture`), Football
(`football_scene.cpp`, `title_scene.cpp`), Farm (`farm_world_scene.cpp`'s HUD and map textures), Sandbox
(`NoiseScene`, and the engine's dialog portrait, migrated in #219).

A textured panel no longer shares an archetype with a plain one. Siblings under a `UIRect` parent paint and stack in the
order they were made: `UIRect` brings `flecs::OrderedChildren` with it, so a game adds nothing (#264). One limit: a
parent that already has children of several archetypes when it gets `UIRect` keeps those in archetype order; children
added afterward follow in order.

The fields are gone: a texture is the pair, `-1` is no pair. A path texture is shared and freed with its last pair; a
runtime image (`assets::CreateImage`, `UpdateImage` for new pixels) is destroyed by its maker. A file that fails to load
still gets an Asset, with no pixels, and the element draws as if it had none: where a game checked the handle for
`-1`, check `texture.get<assets::ImageData>().width > 0`. Scripts use `GetPanelTexture` / `SetPanelTexture`,
`GetImageTexture` / `SetImageTexture`, `GetButtonTexture` / `SetButtonTexture` and `GetButtonIcon` / `SetButtonIcon`;
`Image.texture` is no longer a script field. The level JSON `"texture"` fields are unchanged.

### `assets::MeshParts::parts` holds `MeshPart`s, not `MeshBounds` (#290)

Old: `mesh.get<assets::MeshParts>().parts[i]` is the part's `MeshBounds`
New: `.parts[i].bounds`; the part also has `first_index`, `index_count` and `material` (its material Asset)
Used by: none outside the engine.

### `FrustumCullRadius` → removed (#222)

Old: `e.set<render::FrustumCullRadius>({.radius = r})` to cull an entity by its position
New: nothing: the Renderer culls every item by its bounds (`DrawItem::bounds`), a shape's from its size and a model
part's from its mesh Asset (`assets::MeshParts`).
Used by: Farm (`creature_system.cpp`, `farm_world_scene.cpp`).

Delete the `set` calls. A model whose parts' bounds are wrong for culling is fixed in the asset.

### `TextureCache`, `MeshCache`, `DynamicMeshCache`, `AnimationSetCache`, `FontCache` and the 3D pass state → removed (#222)

Old: the render module's singletons `TextureCache`, `MeshCache`, `DynamicMeshCache`, `AnimationSetCache`, `FontCache`,
`Render3DState`, `RenderQueue`, `PointLightQueue`, `CameraFrustum` and `PointLightOverflowLog`
New: the Renderer keeps its GPU copies of Assets itself (`render::AssetCache`), and the Frame's items, lights and view
are in `RenderFrame`.
Used by: no game in the build.

### `RenderStats::enqueue_ms` → removed (#222)

Old: `RenderStats::enqueue_ms`, and the `render.enqueue_ms` and `render.enqueue_threads` profiler plots
New: nothing; extraction's cost shows in its systems' Tracy zones. `RenderStats` is what the Renderer did in the last
Frame, copied by App after each Render, and stays zero in a world with no Renderer.
Used by: no game in the build.

### `RenderStats::queued` → `RenderStats::batched` (#222)

Old: `RenderStats::queued` and `queued_quads`, `queued_cubes`, `queued_spheres`, `queued_capsules`, `queued_meshes`,
and the `render.queued.*` profiler plots
New: `RenderStats::batched` and `batched_quads` … `batched_meshes`, and the `render.batched.*` plots. They count the
unit meshes and model parts the opaque batch drew after culling: a capsule counts three.
Used by: no game in the build.

### `entity.disable()` to stop drawing a subtree → add `render::Hidden` too (#223)

Old: `crabnado.disable()`, relied on to stop the entity's children (Crabnado's funnel) drawing
New: `crabnado.disable(); crabnado.add<render::Hidden>();`, and `enable()` with `remove<render::Hidden>()`
Used by: Crabnado (`SetCrabnadoPresent` in `campaign.cpp`).

Rendering doesn't inherit `Disabled`: a disabled parent's children still draw. `Hidden` hides the entity and its whole
`ChildOf` subtree, lights included, and touches no system, so keep `disable()` for the systems it should stop. Change
the function's comment, which says a disabled entity is skipped by every render query.

### `render::PostProcess` → new: a level's exposure and tone curve (#346)

Old: none
New: `world.set<render::PostProcess>({.exposure = 0.5F});`, `exposure` in stops (EV) and `tone_desaturation`, both 0 by default
Used by: no game yet.

Per level, unlike `RenderSettings`: set it in a scene's `Load()` or its level JSON (see "JSON fields").

### `PointLight::casts_shadows` → new, off by default (#358)

Old: none
New: `PointLight{.range = 6.0F, .casts_shadows = true}`; `"casts_shadows": true` in a level's `"point_light"`;
`light.casts_shadows = true;` in scripts
Used by: Sandbox.

Nothing to change. Each such light draws the casters within its `range` up to six times a Frame, so turn it on for a
scene's few main lamps and keep their range short. A lamp's own model around the light blocks it:
turn off its `cast_shadow`.

### `render::SpotLight` → new (#356)

Old: none
New: `SpotLight{.intensity = 2.0F, .range = 8.0F, .inner_angle = 15.0F, .outer_angle = 25.0F}`, the angles in degrees from the
cone's axis to its side. It shines along the entity's -Z or toward its `LookAt` target
Used by: no game yet.

A ring of point lights standing in for a beam can become one. Code that switches over `LightKind` gains a `Spot`.

### `PostProcess::bloom` → new, 0.04 by default: every 3D scene glows a little (#353)

Old: none
New: `world.set<render::PostProcess>({.bloom = 0.0F});` to turn it off, or `"bloom"` in the level's `"post_process"`
Used by: no game yet; all draw with the default.

Unlit colors glow too and are no longer exactly as authored: a few levels off beside bright ones, much more beside large pure
white (255) ones. Use an off-white, or 0. The 2D list doesn't change. See the render README, "Bloom".

### `NormalMap`, `OrmMap` and `EmissiveMap` → drawn (#349)

Old: the pairs were carried, and nothing read them
New: the standard surface reads all three, times `Material`'s `roughness`, `metallic` and `emissive`
Used by: no game yet.

An `EmissiveMap` shows only under an `emissive` that isn't black, and the metals of an `OrmMap` under a `metallic` above 0.
An entity's own map replaces that map on every part of its model, but the part's factors still multiply it.

### A glTF file's normal, metallic-roughness and emissive maps → drawn (#349)

Old: loaded, not shown
New: shown, with the file's tangents (derivatives of the UVs for a skinned or animated model)
Used by: any game with a textured glTF model; none today.

Occlusion counts only when it is the metallic-roughness image itself. Otherwise it is dropped with a warning, and the
model's `OrmMap` is a copy of that image without its red channel, not the image file's own Asset.

### `DirectionalLight::specular_strength` and `shininess` → `Material::roughness` (#348)

Old: `.specular_strength = 0.35F, .shininess = 24.0F`; in scripts `light.shininess = 24.0f;`
New: delete them. A highlight belongs to the material: `Material{.roughness = 0.4F}`
Used by: no game's code; levels, see "JSON fields".

### `Material::metallic`, `roughness`, `emissive`, `emissive_strength` → new (#348)

Old: none
New: `Material{.metallic = 1.0F, .roughness = 0.3F, .emissive = {255, 120, 0, 255}, .emissive_strength = 4.0F}`; the
defaults are 0, 0.6, black and 1
Used by: no game yet.

### `Material::normal_scale`, `occlusion_strength` → new, 1 by default; a glTF file's are drawn (#381)

Old: a file's `normalTexture.scale` and `occlusionTexture.strength` were ignored
New: both are read into the material Asset; level JSON's `"material"` takes them too
Used by: no game.

A surface shader's own param can't be called `normal_scale` or `occlusion_strength` any more. A normal map whose normals
aren't of unit length draws rougher than before: normalize it.

### glTF metallic, roughness and emissive factors → drawn (#348)

Old: a model's factors were read and dropped
New: they are on its `<file>#material/<name>` Assets and always win over the entity's own `Material`
Used by: any game with a glTF model (Sandbox's robot).

glTF's defaults are metallic 1 and roughness 1, so a file that leaves `metallicFactor` out is a metal, and dark. Export it
as 0, or set `"material": {"metallic": 0.0}` on that Asset in the level's `"assets"` section.

### glTF base color factors and `COLOR_0` → converted to sRGB on import (#346)

Old: the file's linear values were stored as they are, so a flat-colored model drew too dark
New: `Material::color` of a `<file>#material/<name>` Asset and `MeshAsset::colors` hold them sRGB-encoded, like every
authored color, so the model's colors match other viewers
Used by: any game with a model colored by factors or vertex colors rather than a texture.

A level that sets such a material's `color` in its `"assets"` section still means the color it names.

### `RenderStats::gpu_passes`: the `resolve` row → gone (#346)

Old: a `resolve` row with `msaa_samples` 4
New: the `output` row includes it, since the tone map reads the samples itself
Used by: no game's code.

### `Material::wireframe` → removed; debug wires go on `LineQueue` (#301)

Old: `render::Material{.wireframe = true}`, `material.wireframe` in a script
New: push the edges as `render::Line3D` onto `render::LineQueue` (`DrawLine3D` in a script); for a shape that must not hide
what is behind it, a `render::Translucent` tag and a color with some alpha
Used by: Sandbox (`RaycastScene`'s swept sphere, now translucent).

### `SkinPose::animation_set` / `clip` / `time`, `RenderLight::shadow_ground_y` / `shadow_color` → removed (#301)

Old: reading them from the `RenderFrame`
New: a posed model's joints are `joint_count` entries of `RenderFrame::joint_matrices`; a model that isn't posed has no
`skins` entry. The `DirectionalLight` component lost both shadow fields too (#344).
Used by: no game.

## JSON fields

Level, scene, prefab and config fields in a game's `assets/`.

### `"material": {"wireframe": ...}` → removed (#301)

Old: `"material": {"wireframe": true}`
New: nothing. An old level that still has the key loads, and the key is ignored.
Used by: no game's levels.

### `"directional_light": {"shadow_ground_y": ..., "shadow_color": ...}` → removed; `"shadow_distance"` (#344)

Old: `"directional_light": {"casts_shadows": true, "shadow_ground_y": 0.0, "shadow_color": [8, 10, 14, 115]}`
New: `"directional_light": {"casts_shadows": true}`, adding `"shadow_distance": 40.0` for a reach other than 80 m
Used by: Sandbox, Signal Room (both done).

An old level that still has the two keys loads, and they are ignored.

### `"directional_light": {"specular_strength": ..., "shininess": ...}` → removed (#348)

Old: `"directional_light": {"intensity": 1.0, "specular_strength": 0.35, "shininess": 24.0}`
New: `"directional_light": {"intensity": 1.0}`, and `"roughness"` on the materials
Used by: Sandbox (done).

An old level that still has the two keys loads, and they are ignored.

### `"material"`: `"metallic"`, `"roughness"`, `"emissive"`, `"emissive_strength"` → new (#348)

Old: none
New: `"material": {"metallic": 1.0, "roughness": 0.3, "emissive": [255, 120, 0, 255], "emissive_strength": 4.0}`, all optional
Used by: no level yet.

### `"normal_map"`, `"orm_map"`, `"emissive_map"` → new (#349)

Old: none; only C++ and scripts could set them
New: `"normal_map": {"path": "textures/x_normal.png"}` and the same for the others, beside `"albedo"`
Used by: no level yet.

### `"spot_light"` → new (#356)

Old: none
New: `"spot_light": {"color": [255, 235, 200, 255], "intensity": 2.0, "range": 8.0, "inner_angle": 15.0, "outer_angle": 25.0}`,
all optional, and `"refs": {"look_at": "<entity>"}` to aim it
Used by: Sandbox (`demo.level.json`).

### `"post_process"` → new, in a level's `"singletons"` (#346)

Old: none
New: `"post_process": {"exposure": 0.5, "tone_desaturation": 0.0, "bloom": 0.04}`, all optional
Used by: no level yet.

### `"shader": {"stages": [...]}` → `"material"` fields, or `"shader": {"path": ...}` (#220)

Old: `"shader": {"stages": [{"type": "vertex", "path": "tilemap.vs"}, {"type": "fragment", "path": "tilemap.fs"}]}`
New: `"material": {"color": [255, 255, 255, 255], "unlit": true, "cast_shadow": false}`, adding `"alpha_cutoff": 0.5`
for `cutout.fs` or Farm's `upright.fs`; a material's own look is `"shader": {"path": "shaders/x.wgsl"}`
Used by: Farm (`farm_world_map.level.json`'s `BasicSheet` and `ObjectSheet`). Sandbox's `tilemap_map.level.json` was
migrated in #220.

A sprite atlas's `"material"` is now kept: the atlas used to overwrite it with a plain white one. Give it the white
`color` explicitly, since a level `material` defaults to grey. `"cast_shadow": false` keeps the old look; the named
shaders drew no projected shadow, and a sheet that casts one now gets the cutout's holes in it.

## Shaders

Shader files, their uniforms, and the inputs the engine binds.

### `cutout.fs` fade uniforms and the vertex-alpha "fadeable" flag → plain opacity (#232)

Old: `cutout.fs` declared `fadeFocus`, `fadeScreenPos`, `fadeRadius`, `fadeStrength` and `fadePass`, and read the
vertex alpha as a "fadeable" flag (1 = may fade) instead of as opacity
New: `cutout.fs` discards texels whose texture alpha is below 0.5 and draws `texel * vertex color * colDiffuse`. The
vertex alpha is plain opacity, and the engine binds no fade uniforms.
Used by: Sandbox.

A mesh that baked a vertex alpha of 1 as the flag draws as before. One that baked 0 for "never fades" now draws
invisible: bake 1. `cutout.fs` also multiplies in `colDiffuse` now, so `Material.color` tints a cutout mesh where it
was ignored before: keep it white for the old look. #220 then deletes `cutout.fs` for `Material` fields, below.

### Farm's `upright.fs` fade → the engine `cutout.fs`, optional (#232)

Old: `"path": "upright.fs"` in `farm_world_map.level.json`'s `ObjectSheet`, a game shader that alpha-tests the texture
and multiplies the vertex alpha in as opacity, so the occluder mesh fades. It never used the engine's fade uniforms,
so it keeps working unchanged.
New: superseded by #220's entry below, since `cutout.fs` is gone.
Used by: Farm.

### `tilemap.vs`, `tilemap.fs`, `cutout.fs` → `Material.unlit` and `Material.alpha_cutoff` (#220)

Old: a material drawn with the engine's `tilemap.vs` + `tilemap.fs` (unlit: texel times vertex color) or `tilemap.vs` +
`cutout.fs` (the same, alpha-tested at 0.5 and tinted by `colDiffuse`)
New: the default lit shader with `Material{.unlit = true}` for the tilemap look, plus `.alpha_cutoff = 0.5F` for the
cutout. In level JSON: `"material": {"unlit": true, "alpha_cutoff": 0.5}`.
Used by: Farm (`farm_world_map.level.json`, through `"shader"`; see JSON fields). Sandbox (`tilemap_map.level.json`,
`TranslucentScene`) was migrated in #220.

The lit shader multiplies in `Material.color` where `tilemap.fs` ignored it: keep the color white for the old look. Only
the texture's alpha is tested against the cutoff, so a `Translucent` cutout still fades by its vertex alpha.

### Farm's `upright.fs` → `Material.unlit` and `Material.alpha_cutoff` (#220)

Old: `"shader": {"stages": [{"type": "vertex", "path": "tilemap.vs"}, {"type": "fragment", "path": "upright.fs"}]}` on
`farm_world_map.level.json`'s `ObjectSheet`
New: `"material": {"color": [255, 255, 255, 255], "unlit": true, "cast_shadow": false, "alpha_cutoff": 0.5}`; then delete
`games/farm/assets/shaders/upright.fs`, which nothing can load any more, and its mention in
`upright_object_mesh_builder.cpp`
Used by: Farm.

The occluder mesh still fades: the vertex alpha is plain opacity under the cutoff, as `upright.fs` drew it.

### `assets/shaders/lighting.glsl`, `lit.*`, `lit_inst.vs`, `lit_skinned.vs` → `assets/shaders/wgsl/` (#301)

Old: `#include "lighting.glsl"` and `SceneLighting(position, normal)` in a GLSL shader
New: a surface shader in WGSL, which the engine lights (`src/engine/render/README.md`, "Surface shaders")
Used by: no game.

### Colors in a surface shader → linear (#346)

Old: `in.color`, `material.color`, `color` params and `tex_albedo` were read as sRGB-encoded values, and the result was
clamped to 1
New: they arrive as linear light, and `albedo` and `emissive` are linear; `emissive` can be brighter than 1
Used by: Sandbox (`stripes.wgsl`, migrated in #346).

- A color texture of the shader's own arrives as stored: `srgb_to_linear(textureSample(tex_x, samp_x, uv).rgb)`. A data
  texture (noise, a mask) needs no change.
- A color written as a WGSL literal was sRGB: wrap it in `srgb_to_linear(vec3f(...))`.
- A vertex color used as data (a sway weight, say) is converted too, in `vertex_offset` as well. Its alpha isn't.

### `SurfaceOut.metallic` and `roughness` → drawn; `standard_surface()` fills them (#348)

Old: nothing read them, and `standard_surface()` returned a black `emissive`
New: they shape the lighting, and `standard_surface()` returns the material's `metallic`, `roughness` and emissive
Used by: Sandbox (`stripes.wgsl`, nothing to change).

A shader that builds its own `SurfaceOut` must set both: left at 0, a roughness of 0 is a mirror. `emissive`,
`metallic` and `roughness` are the engine's names now, so a param in `shaders.json` can't use them.

### `SurfaceIn` → gains `tangent` and `front_facing`; `perturb_normal()` follows glTF (#349)

Old: `perturb_normal()` took its frame from derivatives alone, with x backward
New: it uses `in.tangent` where the mesh has one, and x and y point as in a glTF normal map
Used by: no game's shader.

A shader that only passes `in` on needs no change; one that builds a `SurfaceIn` gives the two new members.
`standard_surface()` now fills `normal` and `occlusion` from the maps.

## Asset paths

Where engine-provided or game assets now live, and how they are named.
