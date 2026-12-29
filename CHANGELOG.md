# Changelog

Framework releases, newest first. Each entry opens with the version's highlight, then lists what changed by area.
Releases up to 0.10.0 were back-filled from the git tags, so they hold highlights rather than every change. Game Targets carry their own `project()` version, and their
releases are noted under the Framework release they shipped with.

## 0.19.0 - 2026-12-29

**Highlight: physically based materials in HDR light, real shadows from the sun, spot lights and point lights, and an
Environment that lights every surface and shows in its reflections.**

Every 3D scene looks different after this upgrade, and there is no switch back. `docs/render-migration.md` has the old
and new form of each change below, and values to start a retune from.

### Breaking changes

- **Lighting is linear and HDR** (#365): lights add up without a limit and a tone curve brings the sum to the screen, so
  every lit surface changes. Retune light intensities, the environment and the level's `exposure`. Unlit opaque colors,
  3D lines and the clear color stay as authored apart from bloom; the 2D list and the UI don't change.
- **Translucency and tints** (#365) mix as linear light. A see-through unlit color near white can look almost solid:
  lower its alpha. A color times a texture or vertex color shifts slightly.
- **The sun casts real shadows** (#361): any level whose `DirectionalLight` has `casts_shadows` on, the default, now
  shows them on every lit surface and pays for them. With several suns, the one with the lowest entity id lights the
  scene.
- **Bloom is on by default** (#372), at 0.04. Large pure white unlit surfaces glow strongly: use an off-white, or set
  `"bloom": 0` in that level.
- **`render::Environment` replaces `AmbientLight`** (#369), in C++, scripts and level JSON. Use
  `Environment::Constant(color, intensity)`, or `"environment"` with `sky`, `horizon` and `ground` under
  `"singletons"`. An old `"ambient_light"` key gives the level the default light.
- **A scene's light ends with it** (#365): leaving a scene removes its `Environment` and `PostProcess`. Set them in the
  scene's `Load()` or its level, not once at start-up.
- **glTF materials** (#367, #368): a file's metallic, roughness and emissive factors and its maps are drawn. A file that
  leaves out `metallicFactor` is a metal, and dark: export it as 0, or set `metallic` in the level's `"assets"`.
- **Surface Shaders** get colors as linear light (#365), so wrap a color literal or a color texture of the shader's own
  in `srgb_to_linear`. One that builds its own `SurfaceOut` sets `metallic` and `roughness` (#367), and one that builds
  a `SurfaceIn` sets `tangent` and `front_facing` (#368). A param can't be called `metallic`, `roughness`, `emissive`,
  `normal_scale` or `occlusion_strength` (#367, #381).
- **Asset components are `flecs::Sparse`** (#340): a `run()` system that reads one with `it.field<T>(index)` uses
  `it.field_at<T>(index, row)`. `each()` and `get<T>()` work as before.

### Removed

- **`DirectionalLight::shadow_ground_y` and `shadow_color`** (#362): delete them from code and scripts. Level JSON that
  still has them loads and ignores them.
- **`DirectionalLight::specular_strength` and `shininess`** (#367): a highlight now belongs to the material, so set
  `Material::roughness`. Old level JSON keys are ignored.
- **The `resolve` row of `RenderStats::gpu_passes`** (#365): the `output` row includes it.

### Added

- **Shadows**
  - **Sun** (#361, #362, #364): soft-edged cascades that hold still as the camera moves.
    `DirectionalLight::shadow_distance` (80 m) sets their reach, and `RenderSettings` has `shadow_cascades` (1 to 4,
    default 4) and `shadow_map_size` (2048, 1024 on the web).
  - **Spot and point lights** (#376, #377): set `casts_shadows`, off by default. `RenderSettings::max_shadowed_lights`
    (8) and `shadow_atlas_size` (4096, 2048 on the web) cap the cost; past the cap the least important lights shine
    without a shadow.
  - **Kept between Frames** (#379, #380): a spot or point light's shadows are drawn again only when something in them
    changed. Author a `range` on a light that flickers, so its brightness never causes a redraw.
- **Lights and environment**
  - **`render::SpotLight`** (#375), or `"spot_light"` in level JSON: a cone set by `inner_angle` and `outer_angle`, in
    degrees from its axis. It shines along the entity's -Z or toward its `look_at` target.
  - **Environment gradient and reflections** (#369, #370): light differs from above, the side and below, and surfaces
    reflect it by their roughness. Animating `intensity` is free; animating a color or `rotation` refilters the
    reflections every Frame.
  - **Environment images** (#371): `"image"` names an equirectangular `.hdr` that lights the scene, and
    `"draw_background"` shows it as the sky. In C++ it is the `EnvironmentImage` Asset Role.
- **Materials**
  - **`metallic`, `roughness`, `emissive` and `emissive_strength`** (#367) on `Material`, in C++, scripts and level
    JSON. `KHR_materials_emissive_strength` is read from glTF.
  - **`"normal_map"`, `"orm_map"` and `"emissive_map"`** (#368) in level JSON, or the same maps from a glTF file. An
    entity's own map replaces the file's.
  - **`normal_scale` and `occlusion_strength`** (#381), also read from glTF.
- **Picture**
  - **`render::PostProcess`** (#365, #372): `exposure` in stops, `tone_desaturation` and `bloom` for each level, or
    `"post_process"` under `"singletons"`.
  - **`RenderSettings::depth_prepass`** (#373), off by default: it was slower in every scene measured. Try it where
    costly surfaces hide each other.
- **Scripts** (#381) get and set `Environment`, `PostProcess` and the environment image with global functions such as
  `GetPostProcess()` and `SetPostProcess()`, and have math functions (`sin`, `sqrt`, `pow`, ...). In C++,
  `SingletonAccess::ReadWrite` gives a registered singleton a script setter.
- **System Stats** has a false-color exposure view with live exposure, desaturation and bloom sliders (#366, #372),
  colors and frustums for the sun's cascades (#364), and a view of the shadow atlas (#376).
- **Web crash message** (#342): when a running web game crashes, the page says so and asks the player to reload, instead
  of showing a frozen picture.
- **Sandbox Shadows scene** (#378): every kind of shadow side by side.

### Changed

- **Sandbox, Crabnado, Signal Room and Farm** are retuned for the new lighting (#374, #381). Football is all 2D and
  looks the same.
- **Sandbox's Cube scene** has two spot lights (#375).

### Fixed

- **Scene switches over the Remote API** (#340): the Frame being drawn keeps its asset data, so a switch no longer logs
  shader errors or reads the wrong textures.
- **Debug panels** (#341): a panel dragged off the window or the web canvas and released there stops following the
  mouse.
- **glTF colors** (#365): base color factors and vertex colors are read as linear, as the format says, so such models
  are no longer too dark.
- **`perturb_normal()`** (#368): its x axis points the way a glTF normal map expects.

### Documentation

- `docs/render-migration.md` covers the new lighting, materials and shadows, and ADR 0014 records the shadow map
  decisions (#361 to #381).
- The Sandbox smoke test closes its world with Title active, to guard the crash fixed in 0.17.0 (#337), and fails on a
  script that doesn't compile or throws (#381).
- Test processes no longer share a scratch folder, so they can run in parallel (#381).

### Pull requests

- #337 test(render): close the smoke test's world with Title active (#316)
- #340 fix(render): keep a Frame's asset data in place until it is drawn (#328)
- #341 fix(window): tell the debug UI about a button released off the window (#256)
- #342 feat(web): say so on the page when a running game crashes (#333)
- #361 feat(render): sun shadows on any surface (#343)
- #362 feat(render): stable sun cascades (#344)
- #364 feat(render): soft sun shadows and cascade debug views (#345)
- #365 feat(render): linear HDR lighting with a tone curve and exposure (#346)
- #366 feat(render): false-color exposure view and live HDR controls (#347)
- #367 feat(render): metallic, roughness and emissive materials (#348)
- #368 feat(render): normal, ORM and emissive maps (#349)
- #369 feat(render)!: an Environment gradient replaces AmbientLight (#350)
- #370 feat(render): surfaces reflect the Environment (#351)
- #371 feat(render): environment images and a sky background (#352)
- #372 feat(render): bloom (#353)
- #373 feat(render): optional depth prepass, off by default (#354)
- #374 feat(sandbox): scenes retuned for the new lighting (#355)
- #375 feat(render): spot lights (#356)
- #376 feat(render): spot light shadows (#357)
- #377 feat(render): point light shadows (#358)
- #378 feat(sandbox): a Shadows scene for every kind of shadow (#359)
- #379 feat(render): redraw shadow tiles only when something changed (#360)
- #380 fix(render): findings from the review of the render stack
- #381 fix(render): follow-ups from the render stack

## 0.18.0 - 2026-12-28

**Highlight: WebGPU is the only Renderer; raylib, GLFW, rlImGui and the GLSL shaders are gone.**

Every Game Target now draws through WebGPU in an SDL3 window, with no build option to set. `docs/render-migration.md`
has the old and new form of each removed call below.

### Breaking changes

- **Web builds need a browser with WebGPU** (#338): without it the page says so and the game doesn't start. A custom web
  shell drops its WebGL 2 check.
- **Planar shadows are no longer drawn** (#338): `shadow_ground_y` and `shadow_color` still load and do nothing. Shadows
  come back as shadow maps in render phase 4, so keep `cast_shadow` and `casts_shadows` as they are.
- **Default font** (#338): text with no game font is drawn in Inter, the font `MeasureText` measured it in, not in
  raylib's pixel font.
- **Image formats** (#338): PNG, JPEG, BMP, TGA and GIF (its first frame) load. QOI and DDS no longer do; convert them.
- **Games in their own repository** (#338) drop `raylib` and `glfw3` from their `vcpkg.json` and copy our `dawn`,
  `sdl3`, `dbus` and `imgui` entries.
- **`assets::DecodeImageBytes`** (#338) takes only the bytes, and tells the image's type from them.
- **`RenderFrame`** (#338): `SkinPose` loses `animation_set`, `clip` and `time`, and `RenderLight` its two shadow fields.
  A model that isn't posed has no `skins` entry. `DrawPasses` has one `opaque` list in place of `direct` and `batched`.

### Removed

- **raylib, GLFW and rlImGui** (#338), with `RaylibRenderer`, `RaylibWindow` and the GLSL shaders. A game can't call
  them through the engine.
- **`ENGINE_RENDERER`** (#338), the `webgpu` vcpkg feature and the `*-webgpu` presets: `desktop`, `desktop-test` and
  `wasm` build WebGPU.
- **`Material::wireframe`** (#338), in code, scripts and level JSON, where an old key is ignored. Push debug wires onto
  `LineQueue`.
- **`gfx::LoadShaderSource` and `render::DrawProjection`** (#338): use `gfx::ShaderSource` and
  `render::ReversedZProjection`.

### Changed

- **Skinned models are culled** (#338) by the bounds of their Pose, like any other item.
- **Sandbox raycast** (#338): the swept sphere is see-through instead of a wireframe.

### Documentation

- ADR 0011 supersedes the GPU half of ADR 0009, and the render and window READMEs describe WebGPU and SDL3 only (#338).
- CI builds one WebGPU leg per platform (#338).
- `tools/screenshot.ps1` opens web builds with Chrome's software WebGPU (#338).

### Pull requests

- #338 feat(render)!: make WebGPU the only renderer and delete raylib (#301)

## 0.17.0 - 2026-12-27

**Highlight: a WebGPU Renderer at parity with raylib, opt-in behind `ENGINE_RENDERER=webgpu`, a glTF importer that
feeds collision, bounds and animation from one read, and skeletons posed on the CPU.**

raylib is still the default, and no Game Target has to change its build. `docs/render-migration.md` has the old and new
form of each renamed or removed call below.

### Breaking changes

- **Unused Assets live one Frame longer** (#309): a path Asset whose last pair goes is destroyed at the start of the
  next Frame, not at the end of this one. A test that expects a released Asset to be gone steps once more.
- **`assets::MeshParts::parts`** (#317) holds `MeshPart`s, not `MeshBounds`. Read `.parts[i].bounds`; a part also has
  its index range and its material Asset.
- **Skinned nodes in model files** (#317): a skinned node's own transform no longer moves its vertices, as glTF
  specifies, so bounds and mesh colliders of such a model can shift. Clip names are no longer cut to 31 characters, so a
  game that names a longer clip uses its full name.
- **Scenes load at the root scope** (#329): entities made by the `Load` of a scene that a module's constructor activates
  no longer sit under that module. `game.GameModule.TitleUI` is now `TitleUI`, as it already was after a scene switch.
  A script, test or tool that looks one up by its full path drops the module part.
- **`render::LoadShaderSource`** (#307) is `gfx::LoadShaderSource`, in `engine/gfx/shaders/shader_source.hpp`.

### Removed

- **`assets::LoadGltfGeometry` and `assets::LoadGltfClips`** (#317): read `MeshAsset` from `assets::LoadMesh` and
  `AnimationClips` from `assets::LoadAnimationSet`, or call `assets::ImportGltfModel` and `ImportGltfClips` with no
  world.

### Added

- **WebGPU Renderer** (opt-in): build with the `desktop-test-webgpu` or `wasm-webgpu` preset, or set
  `ENGINE_RENDERER=webgpu` with the `webgpu` vcpkg feature (#302). It draws through Dawn on desktop and the browser's
  WebGPU on the web, in an SDL3 window (#304).
  - **What it draws** (#307, #308, #318, #320): shapes, 3D lines, translucency, runtime and glTF meshes with their
    materials, and skinned models posed in a compute pass. Draws batch across materials (#331).
  - **Canvas and text** (#321, #323): 2D draws at the window's real pixels in a letterboxed viewport, and text from an
    SDF atlas is exactly as wide as `MeasureText` says.
  - **`RenderSettings`** (#308): `msaa_samples` is 1 or 4 (default 4), set in code, in `config/render.json` or in System
    Stats.
  - **Surface Shaders** (#324): a WGSL shader names its flags, textures and params in the `shaders.json` beside it. A
    material sets them in level JSON's `"shader"` object, or from a script with `SetSurfaceFlag`, `SetSurfaceParam` and
    `SetSurfaceTexture`. `SurfaceIn.time` is still 0.
  - **GPU Timings panel** (#306): time per pass, with a history graph. The raylib build shows "Not supported".
  - **Unsupported devices** (#326): a player with no usable GPU gets a plain message, or on desktop the offer of a slow
    software mode.
  - **Device loss** (#327): a lost GPU device is replaced and every Asset uploaded again. After repeated failures the
    game stops with a message. `render::DeviceLossDrill` forces a loss.
  - **macOS** (#334): Intel Macs build with the `macos-intel-test-webgpu` presets and draw on Metal.
- **glTF importer** (#317): `assets::MeshAsset` holds a model's vertices, indices and skin on the CPU, and each glTF
  material is an Asset at `<file>#material/<name>`. A file that needs Draco, meshopt or KTX2 fails to load, with an
  error naming the extension.
- **`SkeletonPose`** (#319): each skinned model's Pose is taken on the CPU, only when its clip or time changes, so a
  paused model costs nothing.
- **Level JSON `"assets"`** (#318): edits a model's material by its Asset path. Only the WebGPU Renderer shows the edit.
- **`font::LayoutText`** (#323): places each glyph of a text. `FontMetrics` now carries kerning.
- **Sandbox draw stress** (#330): keys 7 to 9 in the Cube scene set 0, 5,200 or 20,000 items, and U uncaps the Frame
  rate.

### Changed

- **Web memory** (#332): a web game can grow to 512 MB, up from 128 MB. It still starts at 64 MB.
- **Translucent order** (#308): translucent items sort by the distance to the center of their bounds, not to their
  origin, on raylib too. A model whose mesh sits far from its pivot can change places with its neighbors.
- **`MeasureText`** (#323) counts kerning, so text in a game font that has it measures a pixel or so differently. The
  engine font has none.
- **Mesh colliders** (#317) are built from the mesh Asset, so the model file isn't parsed a second time.
- **Render stats** (#331): raylib's `draw_calls` and `instances` count the skinned, runtime, wireframe and translucent
  draws they left out, so they read higher. `RenderStats` can be read over the Remote API.

### Fixed

- **Quitting from the first scene** (#329): closing a game while the scene its module activated at start-up is still
  active, such as a title screen, no longer crashes.
- **Scene switches** (#309): the Renderer no longer reads images that the same Frame had just destroyed.

### Documentation

- `render_image_test` compares WebGPU images with committed goldens and smoke-tests the Sandbox scenes (#309).
- CI builds and tests the WebGPU Renderer on Windows, Linux and the web (#302), and on ARM macOS (#335).

### Pull requests

- #302 build(render): WebGPU build behind ENGINE_RENDERER, with Dawn and CI legs
- #304 feat(render): SDL3 window and gfx start-up: the WebGPU build opens a window
- #306 feat(render): GPU timestamps per pass and the GPU timings panel
- #307 feat(render): WebGPU Renderer skeleton: opaque shapes through the surface shader contract
- #308 feat(render): WebGPU passes: lines, translucency, 4x MSAA, RenderSettings and pipeline warm-up
- #309 feat(render): image tests: goldens, tolerance measurement and Sandbox smoke tests
- #317 feat(assets): glTF importer and MeshAsset on the CPU
- #318 feat(render): meshes drawn on WebGPU with glTF materials and overrides (#291)
- #319 feat(animation): pose skeletons on the CPU and hand SkinPose to the frame (#292)
- #320 feat(render): compute skinning pass on WebGPU (#293)
- #321 feat(render): the letterboxed Canvas and Canvas2D shapes on WebGPU (#294)
- #323 feat(render): SDF text on WebGPU, drawn text equals MeasureText (#295)
- #324 feat(render): Surface Shaders with their own textures and params from shaders.json (#296)
- #326 feat(render): unsupported devices: web shell checks and the desktop software prompt (#297)
- #327 feat(render): device-loss recovery on WebGPU (#298)
- #329 fix(scene): load scenes at the root scope (#316)
- #330 feat(sandbox): Cube draw stress and parity evidence (#299)
- #331 perf(render): batch WebGPU draws across materials (#299)
- #332 fix(build): raise the web build's memory cap to 512 MB (#300)
- #334 feat(window): run the WebGPU build on Intel macOS (#300)
- #335 ci(render): build and test the WebGPU engine on macOS (#300)

## 0.16.0 - 2026-12-14

**Highlight: the engine runs on flecs 4.2.0 and its stage model, UI siblings keep their creation order, and an Image
can fill radially.**

### Breaking changes

- **flecs 4.2.0** (#273): the world is read-only while systems run, and changes queue on a stage. Inside a system or
  observer, change entities through `it.stage()`. `it.world()` is the real world, for pipelines, `Load` and raw reads.
  - Reflection takes the member pointer first: `.member(&T::field, "name")` in place of `.member("name", &T::field)`.
  - `OnSceneActivate` calls `Load` on the real world, so it applies at once. `Tick` and `Unload` get the stage.
  - A reload kept for after the Frame uses `*context->GetWorld()`, since a stage always queues.
  - `emit()` applies what its observers queue on the spot, so an event whose observer changes entities while systems
    run is enqueued instead.
  - An unused path Asset is destroyed at the end of the Frame, not when its last pair goes. A test runs a Frame before
    it expects an Asset gone or reloaded.
  - Release builds of flecs skip its read-only assert, so run the Debug suite to catch a system that writes to the real
    world. Rebuild with `--clean-first` after upgrading: stale objects can link against the old flecs.
- **UI sibling order** (#280): `UIRect` brings `flecs::OrderedChildren`, so UI siblings paint and stack in the order
  they were made. A game that relied on archetype order sees a new order. Drop any `OrderedChildren` a game added to a
  UI parent as a workaround. A parent that already had children of several archetypes when it got `UIRect` keeps those
  in archetype order.

### Added

- **`FillMode::Radial`** (#281): `"fill_mode": "radial"` sweeps the `Image` fill overlay clockwise from the top, for
  cooldown wheels. It binds through the existing `fill` binding and needs no shader. `UIDrawList::PushTriangle` and
  `UIDrawKind::Triangle` draw a single triangle.
- **`App::PollFrame` and `App::RunFrame`** (#279): `Tick` split in two. A game that steps its own world before the Frame
  calls `PollFrame`, reads this Frame's `FrameClock::dt`, then calls `RunFrame`. `Tick` is unchanged.

### Changed

- **System Stats** (#273): observer runs are counted per Frame. The panel used to show a running total.
- **Build time** (#283): CMake no longer scans for C++ modules, and the engine tests share a precompiled header. A clean
  `engine_tests` build takes about half as long. A missing include of a precompiled header can now hide in a test.

### Fixed

- **Script fields** (#278): scripts read and write `FrameClock.time`, a `double`, and the `nine_slice` of `Panel` and
  `Button`, which the binding used to skip with a warning.

### Documentation

- `AGENTS.md`, `CODING_STANDARDS.md`, the `flecs-systems` skill, ADR 0007 and the scene and UI docs describe the stage
  model (#273).
- The app README and `docs/architecture.md` say when to call `Tick` and when to call `PollFrame` and `RunFrame` (#279).

### Pull requests

- #273 feat(ecs)!: run on flecs 4.2.0 and its stage model (#53)
- #278 fix(scripting): expose double and NineSlice members to scripts
- #279 feat(app): split App::Tick into PollFrame and RunFrame
- #280 feat(ui): UIRect brings OrderedChildren so siblings paint and stack in creation order
- #281 feat(ui): radial fill mode for the Image fill overlay
- #283 perf(build): skip module scanning and share a precompiled header across engine tests

## 0.15.0 - 2026-12-11

**Highlight: render phase 1. `Platform` is gone, split into window, input, audio, save and debug modules, files and
runtime resources are Asset entities, one `Renderer` call draws each Frame, and audio plays on miniaudio.**

Every Game Target in the repo is migrated. `docs/render-migration.md` gives the old and new form of each render phase 1
change below; the callback changes (#271) came later and are described only here.

### Breaking changes

- **Callbacks get their world** (#271): code a system calls changes the world through the one it is handed, never one
  captured at setup. Flecs 4.2 will make the real world read-only while systems run.
  - Widget `on_change` and `on_submit`, and the getter and setter of `BindToScript`, take the widget entity first. Reach
    the world with `widget.world()`.
  - `IScriptInstance`'s `OnInit`, `Tick`, `OnDestroy` and `CallFunction`, and a script callback's `Invoke`, take the
    calling world first.
- **`Platform`, `HeadlessPlatform` and `PlatformRef` are gone** (#261): a helper that took a `Platform&` takes the
  `flecs::world`. `EngineContext{}` is a headless world with no setup. What replaces each group of calls:
  - **Window** (#257): read `window::Canvas`, `window::FrameClock` and `window::AssetRoot`, and write
    `window::WindowSettings` (fullscreen, frame rate). Quit with `window::QuitRequest`. A headless clock now advances
    1/60 s for each `App::Tick`.
  - **Input** (#255): read `input::InputState` and `input::TypedText`, or `input::InputSample` for ungated values. Ask
    for the mouse with `input::CursorLock`. Tests write the `InputSample` instead of overriding `HeadlessPlatform`.
  - **Audio** (#260): call `audio::PlaySound(world, handle, {.pitch, .volume})` and `audio::StartSynth(world, source)`.
    Pitch and volume last for one play, and `AudioMix::effects_gain` scales the volume.
  - **Saves** (#254): call `save::Write`, `Read`, `Has`, `Delete` and `List`. Slots and files are unchanged, so existing
    saves load. A headless world, or one without the save module, saves nowhere until `save::SetBackend`.
  - **Debug UI** (#258): panels draw with `debug::GetDebugUi(world)`.
- **Assets are entities, used through pairs** (#235, #237, #240, #243): the loaders in `assets::` return an Asset entity
  instead of an `int` handle, and the Asset is freed with the last pair that names it. `Acquire`, `Release`, aliases and
  the rest of the handle registry are gone. Level JSON paths are unchanged.
  - `AlbedoMap` becomes `(render::Albedo, texture)`, and `MeshPrimitive` becomes `(render::UseMesh, mesh)`.
  - `SkeletalAnimationSet` becomes `(animation::UseAnimationSet, set)`.
  - The `path` and `handle` of `SoundEffect` and `Music` become `(audio::UseSound, sound)` and
    `(audio::UseMusic, music)`.
  - `DynamicMesh` becomes a `UseMesh` pair on an Asset from `assets::CreateMesh`, which its maker destroys.
- **Script asset access** (#269): `self.GetAlbedoMap().path` and the like become methods such as `self.GetAlbedo()` and
  `self.SetAlbedo(path)`. Music is `GetMusicTrack` and `SetMusicTrack`.
- **2D draws go through `ui::UIDrawList`** (#248): push onto the list from an `ecs::OnUI` system; the new
  `ecs::OnUIFlush` phase takes it. `SceneBase::DrawUI` gets the list as a third parameter. Panel, Image and Button
  texture fields become the `PanelTexture`, `ImageTexture`, `ButtonTexture` and `ButtonIcon` pairs, and `CreateButton`
  loses its texture parameter.
- **Games can't draw with their own GLSL** (#249): `cutout.fs`, `tilemap.vs` and `tilemap.fs` are gone, and level JSON's
  `"shader": {"stages": [...]}` only logs a warning. Use `"material": {"unlit": true, "alpha_cutoff": 0.5}`. A sprite
  atlas now keeps the `"material"` its level sets, so give it a white `"color"` for the old look.
- **The Renderer draws the `RenderFrame`** (#251): there are no draw or GPU resource calls to make. `FrustumCullRadius`
  is gone, since every item is culled by its bounds. `RenderStats::queued` is now `batched`, and `enqueue_ms` is gone. A
  test that faked draw calls reads `render::RenderFrame` instead.
- **Text measuring** (#247): use `font::MeasureText(world, font, text, size)` and `font::SetDefaultFont` in place of
  `Platform::MeasureText` and `SetTextFont`.
- **Audio files** (#263): only WAV and Ogg Vorbis play, so convert MP3, QOA, XM and MOD. raylib is built without its
  audio module. A game with its own `vcpkg.json` adds `miniaudio`, takes raylib with `"default-features": false`, and
  lists the framework's `vcpkg-ports/` under `overlay-ports`.

### Removed

- **The occluder fade** (#232): `OcclusionFade`, `TransparentPass` and `Platform::SetOcclusionFade`. Vertex alpha is
  plain opacity, so a mesh that baked 0 for "never fades" now draws invisible; bake 1. Use `render::Translucent` for an
  object that is always see-through.

### Added

- **Rendering**:
  - **`render::Hidden`** (#253): hides an entity and its whole `ChildOf` subtree, lights included, while its systems
    keep running. Set it with `"hidden": {}` in level JSON or `SetHidden(entity, bool)` in scripts.
  - **`Material.alpha_cutoff`** (#249): drops texels whose texture alpha is below it, on lit and unlit materials.
  - **`render::RenderFrame`** (#250): the Frame's draws, lights, materials and Assets as plain data. Headless worlds
    fill it too, so tests can assert on what would be drawn.
- **Assets**:
  - **Runtime textures and meshes** (#240): `assets::CreateImage` and `CreateMesh`, changed with `UpdateImage`,
    `UpdateMeshUVs` and `UpdateMeshColors`. `assets::TextureSampler` sets an image's filter and wrap.
  - **Runtime Assets in scripts** (#269): `CreateImage` and `CreateMesh` on an entity, which destroys them when it goes.
  - **Headless facts** (#235, #237): image sizes and pixels, `assets::MeshBounds`, and clip names and durations in
    `assets::AnimationClips` need no GPU.
  - **Surface Shader and material maps** (#235, #249): `"shader": {"path": ...}` and the `NormalMap`, `OrmMap` and
    `EmissiveMap` roles load as data. Nothing draws them yet.
- **Fonts** (#247): a font module with an engine font (Inter) built in. Set one text's font with the `font::UseFont`
  pair, `"font": {"path": ...}` or `SetFont` in scripts. Measuring gives real widths in a headless world.
- **Window events** (#257): `WindowResized`, `FocusChanged`, `CursorLockChanged` and `CloseRequested`. A
  `CloseRequested` handler can keep the game open to save or confirm.
- **Script globals**:
  - `GetFrameClock`, `GetCanvas`, `SetFullscreen` and `SetQuit` (#257).
  - `SetCursorLock` and `IsCursorLocked` (#255).
  - `WriteSave`, `ReadSave`, `HasSave`, `DeleteSave` and `ListSaves` (#254). A game that registers a global under one of
    these names now clashes.
  - `PlaySound(handle, pitch, volume)` (#260) and `MeasureText` (#247).
- **Offline audio for tests** (#263): `MiniaudioAudio{Output::Offline}` opens no device and returns the mixed samples.
- **Out of Build** (#231): the root CMake and CI skip a game folder that holds `OUT_OF_BUILD.md`. No game has one now.

### Changed

- **Text placement** (#247): layout uses Inter's widths, but text without a game font is still drawn in raylib's wider
  built-in font. Labels can run slightly past text-sized widgets until the engine font is drawn.
- **Draw cost** (#251): extraction makes each drawn entity dearer. Sandbox's Tilemap scene went from 1.06 to 1.39 ms a
  Frame at 5,000 to 10,000 NPCs, and from 6.53 to 9.67 ms near 100,000.
- **UI sibling order** (#248): textured and plain panels under one parent can paint in a different order. Add
  `flecs::OrderedChildren` to the parent, before it has children, to keep creation order.
- **Music** (#243): pointing `UseMusic` at another track starts that track from its beginning, and removing `Music`
  stops it. A file that failed to load is tried again once its Asset has been freed.
- **Web audio** (#263): sounds and the synth pause with the music while the page is hidden.
- **Game Targets** (#262, #265, #266, #267): Crabnado, Football, Signal Room and Farm run on the render phase 1 API.

### Fixed

- **Prefab Assets** (#272): an Asset used by a prefab or a disabled entity counts as in use. It used to be destroyed
  when its last other user went, while the prefab's instances still needed it.
- **Web fullscreen** (#257): it works in a browser, where the call used to throw. A saved fullscreen setting takes
  effect at the first click.
- **Tilemap** (#240): baking a grid twice in one deferred batch no longer leaks a GPU mesh.
- **Panel reflection** (#248): `nine_slice.left` is read at the right offset, where it used to serialize as `NaN`.
- **Muted music** (#263): a track starts at its set volume instead of risking a blip at full level.
- **Farm** (#267): entering the world no longer runs the web build out of memory, and Continue shows the right part of
  the minimap at once.

### Documentation

- `docs/render-migration.md` lists every game-facing change of render phase 1 in old-to-new form (#231).
- `AGENTS.md` covers landing a long series on a `trunk/<name>` branch, and CI runs for `trunk/**` (#246).
- `CODING_STANDARDS.md` says to change the world through the one a callback is handed (#271).
- The format check is limited to C++ files, so it no longer fails on a branch that changes a `.js` file (#263).

### Pull requests

#246 merged `trunk/render` into `main` as one commit. It holds #231 to #237, #240, #243 and #247 to #269 below.

- #231 feat(build): out-of-build marker, render migration guide, four games leave the build
- #232 refactor(render): delete the old occluder fade
- #235 feat(assets): texture Assets as entities with Asset Roles
- #237 feat(assets): mesh, animation-set and shader Assets with CPU bounds and clip metadata
- #240 feat(assets)!: runtime textures and meshes change by writing data
- #243 feat(assets)!: sound and music Assets; the int-handle registry is gone
- #246 ci: run builds for pull requests into and pushes to trunk/** branches
- #247 feat(font)!: font module and headless MeasureText
- #248 feat(ui)!: one 2D list; every 2D draw goes through UIDrawList (#219)
- #249 feat(render)!: alpha_cutoff and SurfaceShader replace named GLSL shaders (#220)
- #250 feat(render)!: RenderFrame and extraction, filled every Frame beside today's drawing (#221)
- #251 feat(render)!: RaylibRenderer draws the whole Frame through one Render call (#222)
- #253 feat(render): render::Hidden hides an entity and its subtree (#223)
- #254 feat(save)!: saves leave Platform for a save module backend (#224)
- #255 feat(input)!: input comes from an InputSample the window's poll fills (#225)
- #257 feat(window)!: the window leaves Platform for a Window module (#226)
- #258 feat(debug)!: the debug UI leaves Platform for a debug module backend (#227)
- #260 feat(audio)!: audio leaves Platform for an audio module backend (#228)
- #261 feat(engine)!: delete Platform (#229)
- #262 feat(crabnado): migrate to the render phase 1 API and rejoin the build
- #263 feat(audio)!: audio plays on miniaudio (#230)
- #265 feat(football): migrate to the render phase 1 API and rejoin the build
- #266 feat(signal-room): migrate to the render phase 1 API and rejoin the build
- #267 feat(farm): migrate to the render phase 1 API and rejoin the build
- #269 feat(scripting)!: Asset Roles are Entity methods; scripts make runtime Assets (#236)
- #271 refactor!: callbacks use the world they are handed (#270)
- #272 fix(assets): count prefabs and disabled entities as Asset users

## 0.14.1 - 2026-12-08

**Highlight: a built-in ImGui System Stats panel with its own sampling singleton, a fix for parent Transform sets that
re-seeded unchanged children, and the WebGPU renderer direction recorded as ADRs.**

### Removed

- **`ui::CreateSystemStatsPanel` and `ui::RegisterSystemStatsPanelSystems`** (#239): deleted, not shimmed. A Game Target
  that calls them stops compiling; delete the calls. The raylib F4 panel and its `ui/system_stats_panel` files go too.

### Added

- **System Stats panel** (#239): a built-in ImGui panel under backtick, beside Engine. It shows the frame, system, merge
  and emit times, each with a graph of the last 120 samples, the render stats, and a sortable table of systems under
  collapsible module rollups, colored by severity. It has **Record telemetry** and **Hide flecs internals** checkboxes.
- **`profiling::SystemStats`** (#239): a singleton that `SystemStatsSample` fills at PostFrame, so no panel owns the
  sampling. It runs while the panel is open, telemetry records, Tracy is built in, or `ProfilerConfig` writes a file.
- **Telemetry without a panel** (#239): a headless engine writes `StatsTelemetry` JSONL with no panel open. The keys
  match what `tools/stats-viewer.html` reads.
- **Debug UI helpers** (#239): `platform/debug_ui.hpp` gains `TreeNode` and `TreePop`, `BeginTable` and `EndTable` with
  `TableSorting`, `PlotLines` and `SetNextPanelRect`.

### Changed

- **Stats panel key** (#239): the panel opens with backtick, the Engine panel's key, instead of F4.
- **Observer runs** (#239): observer rows leave the system table, since they had no timing. Observer runs show on the
  world line.
- **Telemetry window values** (#239): stored as floats, so recorded ms carries float precision. The JSONL format and the
  `<system>.ms` and `<system>.ent` plots are unchanged.
- **`ENABLE_DEBUG_UI=OFF`** (#239): the panel disappears, but telemetry still records.

### Fixed

- **Parent `Transform` sets** (#238): a same-value set no longer re-seeds unchanged descendants. A parent set to its
  current value fires no `WorldTransform` events and pushes no bodies, where 5,000 static children used to fire 5,000
  of each. A dynamic child body that physics moved stays where it is, rather than snapping back to its authored
  `Transform`.

### Documentation

- ADR 0010 accepts the whole-frame renderer seam, with `RenderFrame` as data and one `Renderer::Render` call (#138).
- ADR 0011 picks WebGPU through Dawn for one WGSL renderer on desktop and the web. The web build moves off WebGL 2 at
  the swap, and no fallback is named (#138).
- ADRs 0012 to 0014 (CPU entities for Assets, pure surface shaders, shadow maps) and four research notes join
  `docs/adr/` and `docs/research/` (#138).

### Pull requests

- #138 docs(adr): whole-frame renderer seam and WebGPU through Dawn
- #238 fix(spatial): stop the Transform seed at unchanged descendants
- #239 feat(debug)!: ImGui System Stats panel, sampling moved to a SystemStats singleton

## 0.14.0 - 2026-12-07

**Highlight: world orientation as a quaternion, std containers in reflected components, a shared headless test world,
and debug drawing for physics shape queries.**

### Breaking changes

- **`WorldTransform.rotation` is now `orientation`, a `glm::quat`** (#200): code that read the Euler `vec3` reads the
  quaternion, or `glm::eulerAngles(orientation)`. `Transform` keeps Euler radians, so level JSON, scripts and the editor
  don't change. Regenerate `scene_test_output/`.
- **`scene_equivalence_test` builds only in `desktop-test`** (#208): it now links GTest, so a plain `desktop` configure
  no longer builds it. Scripts run it from `build/desktop-test/`.

### Added

- **`ScreenProjector::ProjectPoint`** (#207): returns a `ScreenPoint` with the pixel position, `behind` and
  `on_screen`. Behind the camera the position sits on the viewport border, pointing the way the camera would turn,
  for off-screen indicators. `Project` keeps its sentinel, now `ScreenProjector::kBehindSentinel`.
- **Reflected std containers** (#202): `ecs::RegisterVector`, `RegisterDeque`, `RegisterList`, `RegisterSet` and
  `RegisterMap` in `engine/ecs/opaque_containers.hpp` let a component hold one and show it in the Explorer, REST API
  and JSON. Sets and maps are read-only. Register each container type in one translation unit, in the owning module.
- **UI badge** (#197): `CreateBadge` and `ConfigureBadge` pin a small rounded chip to a corner of its parent, with a
  `badge` preset in level JSON whose text binds through `data_binding`.
- **Physics debug drawing of shape queries** (#203): with F3 on, sphere and capsule casts draw their path, shape and
  contact, and overlaps draw their shape and the bounds of each body touched.
- **`test_support::EngineWorld`** (#208): one headless fixture in `tests/support/engine_world.hpp` for Framework and
  Game tests, with `Step`, `StepSeconds`, `RunUntil`, `Lookup`, `Click`, and `Hold`, `Release` and `Tap` for keys.
- **`glm::quat` is reflected** as `quat` (x, y, z, w) for the Explorer and scripts (#200).

### Fixed

- Pathfinding's debug draw skips segments and markers behind the camera instead of drawing toward (-9999, -9999)
  (#207).
- Physics and tilemap observers no longer fire when only their narrowing component (`CharacterBody`, `RigidBody`,
  `TilemapSpec`) is set (#196).

### Documentation

- Agents check formatting of changed lines with `git clang-format --diff origin/main` before calling work done, after
  a one-time clang-format sweep of `src/` and `tests/` (#198).
- CI fails when the committed `scene_test_output/` is out of date (#199).
- The `flecs-systems` skill says to mark a narrowing `with<T>()` term as `.filter()` (#196).

### Pull requests

- #196 fix(physics): make non-triggering with<> terms filters
- #197 feat(ui): add a Badge preset pinned to a parent's corner
- #198 chore: check formatting of changed lines before calling work done
- #199 ci: fail when the committed scene equivalence output is out of date
- #200 feat(spatial): store WorldTransform orientation as a quaternion
- #202 feat(ecs): reflect std containers as opaque Flecs vectors
- #203 feat(physics): debug-draw shape casts and overlaps
- #207 feat(render): ScreenProjector::ProjectPoint keeps behind and on-screen state
- #208 test: shared headless EngineWorld fixture

## 0.13.0 - 2026-12-03

**Highlight: a fuller physics module (jumping, pushing, shape queries, named collision layers), a settings module, and
a stricter component-registration rule.**

### Breaking changes

- **Components must be registered before use** (#193): the build defines `FLECS_CPP_NO_AUTO_REGISTRATION`, so an
  unregistered component type panics at first use, naming the type, instead of registering lazily. A Game Target or
  test fixture registers each type (singletons before they are set) where its owner is set up. The Release test suite
  keeps the assert; shipping builds don't. New `engine/ecs/registration.hpp` holds `IsRegistered<T>` and
  `HasSingleton<T>`.
- **`collision_mask` is enforced** (#154): a contact between two bodies or characters only happens when each mask
  includes the other's layer. Before, the mask was stored and ignored. Content that set a mask now collides less.
  `CharacterBody` gains `collision_mask`.
- **Characters block each other** (#159): every character is registered for character-vs-character collision, with or
  without an `inner_body`.
- **`TransformPropagation` is no longer `Pausable`** (#165): a paused scene still propagates `Transform` to
  `WorldTransform`, so a non-pausable mover like a dialog tween takes effect.
- **A `RigidBody` set no longer teleports the body** (#186): editing a body field no longer snaps a kinematic body back to
  its last `WorldTransform`.
- **`FindScene<Tag>` returns only scene entities** (#152): a system carrying a scene's tag is no longer returned, and
  `ActivateScene` can't activate it. It returns an invalid entity when no scene matches.
- **`SceneBase::InitializePipeline` defaults to `BuildPipelines`** (#157): the default excludes `MenuScene` systems from
  the Frame and fixed-step pipelines and builds a paused pipeline without `Pausable` systems. A scene that relied on
  the old unfiltered default can override `InitializePipeline`.
- **`ScriptComponent::instance` is a `ScriptInstanceSlot`** (#178): it has `->`, `get()` and `bool`, and copying it
  yields an empty slot, so a copied component compiles its own script.
- **A wireframe material ignores lighting on desktop** (#167): its edges draw at the flat tint.
- **Farm's private Tracy `perf_trace` hooks are removed** (#177): they duplicated `InstallFlecsSystemZones()`, which every
  Game Target now gets.

### Added

- **Physics**
  - Character jump: `CharacterMove.jump_speed` (#163).
  - Characters push dynamic bodies, strength from `CharacterBody.push_strength`. A replay applies no pushes (#166).
  - A dynamic `RigidBody` with a `Gravity` falls by that acceleration (#170).
  - `SphereCast`, `CapsuleCast`, `OverlapSphere`, `OverlapCapsule` and `OverlapBox`, with script bindings (#190).
  - Game-defined collision layers by name: a `CollisionLayers` registry, `RegisterCollisionLayer`, and a level
    `collision_layers` singleton. The 5 built-in layers keep their indices, and the cap is 32 (#191).
  - A sandbox `Raycast` demo scene (#172).
- **Settings module** (#174): player settings saved as sections of one save slot. A section is any reflected
  singleton registered with `RegisterSettings<T>`, and audio volume is built in.
- **Audio play options** (#169): `SoundEffect.min_gap` and `pitch_spread`, `audio::PlaySound` options,
  `audio::FindSound` and script bindings.
- **`CameraFollow` and the `FollowTarget` relationship** (#171): a camera tracks any entity with an offset, smoothing and
  bounds, authored in level JSON.
- **UI**
  - A `Button` icon slot (#153).
  - Nine-slice textures for `Panel` and `Button` (#155).
  - A fill overlay on `Image` for cooldown and progress masks, and `Cooldown.progress` (#162).
- **Timer**: `SmoothStep`, cubic, `EaseOutBack` and `EaseOutElastic` easing types, plus the world-free
  `timer::Ease(EasingType, t)` (#179).
- **`engine::spatial::UniformGrid2D`** (#180): a reusable 2D uniform-grid index with no ECS dependency.
- **`mouse.raw_relative`** (#181): an unscaled look delta in window pixels, from `Platform::MouseDeltaRaw()`.
- **`FixedStepConfig::run_while_paused`** (#161): fixed-step Ticks keep running behind a pause menu.
- **`engine::RunApp`** (#177): one entry point for a Game Target's startup, logging, window, Remote API and frame loop.
  All five games' `main.cpp` call it.
- **`SHELL_FILE` argument for `setup_game_target`** (#173): a game supplies its own WASM shell page.

### Changed

- `PhysicsStep` declares the components its queries read, so a component a system added earlier in the same Tick takes
  effect that Tick (#185). The earlier system must declare `.write<T>()`.
- A Frame's collision events come in a stable `(entity_a, entity_b)` order (#184).
- `Acquire` returns the handle from its first load, so there is one `PlatformLoad` per asset (#176).
- The `[Flecs]` log handler and Tracy system zones are installed for every Game Target (#177).

### Fixed

- Contact events recorded from Jolt job threads are locked, which fixes heap corruption when many bodies land in
  one step (#184).
- `Acquire` remembers a failed load and stops retrying and warning. `ClearFailedAssets` retries (#176).
- Replacing a `ScriptComponent`'s script destroys the old instance and runs its `OnDestroy` (#178).
- A child's `WorldTransform` is seeded after its parent's, even when the child's `Transform` was set first (#165).
- A cyclic `@file:` reference in a level logs an error and is skipped, instead of overflowing the stack (#182).
- The primitive enqueue iterator finishes when no `Camera` is active, so Debug builds no longer assert on a leak (#164).
- A UI `EntityField` data binding reads and writes its field (#162).
- The WASM shell and pre-js files resolve against the Framework, not the game's root (#173).

### Documentation

- Jolt's threading model, in the physics README (#188).
- Agents wait on exit codes, and `tools/agent-worktree.js` keeps clangd's index in check (#183).
- The `flecs-systems` skill moves into the repo, rewritten around this framework (#193).

### Pull requests

- #152 fix(scene): FindScene returns only scene entities
- #153 feat(ui): Button icon slot
- #154 feat(physics): enforce collision_mask on bodies and characters
- #155 feat(ui): nine-slice for Panel and Button textures
- #157 feat(scene): SceneBase::BuildPipelines builds every pipeline from one mode filter
- #159 feat(physics): character-vs-character collision
- #161 feat(fixed-step): FixedStepConfig::run_while_paused keeps Ticks running behind a pause menu
- #162 feat(ui): fill overlay on Image for cooldown and progress masks
- #163 feat(physics): character jump
- #164 fix(render): finish the primitive enqueue iterator when no Camera is active
- #165 fix(spatial): seed children after their parent; propagation runs while paused
- #166 feat(physics): characters push dynamic bodies
- #167 fix(render): draw wireframe materials at their flat tint on desktop
- #169 feat(audio): per-sound play options (min_gap, pitch_spread) and FindSound
- #170 feat(physics): rigid bodies fall by their own Gravity
- #171 feat(render): CameraFollow tracks a relationship target with offset, smoothing and bounds
- #172 feat(sandbox): physics raycast demo scene
- #173 fix(cmake): resolve the WASM shell and pre-js files against the Framework, add SHELL_FILE override
- #174 feat(settings): generic settings sections persisted to a save slot, audio built in
- #176 fix(assets): Acquire remembers failed loads and stores the loaded handle
- #177 refactor: share the Game Target entry point as engine::RunApp
- #178 fix(scripting): replace a ScriptComponent's script instead of leaking it
- #179 feat(timer): more easing types and a world-free Ease function
- #180 feat(spatial): add reusable 2D uniform-grid index
- #181 feat(input): add mouse.raw_relative, an unscaled look delta
- #182 fix(level): guard against @file reference cycles
- #183 docs(agents): wait on exit codes; agent-worktree.js keeps clangd in check
- #184 fix(physics): lock contact events recorded from Jolt job threads
- #185 fix(physics): PhysicsStep declares the components its queries read
- #186 fix(physics): a RigidBody set no longer teleports the body
- #188 docs(physics): make Jolt's threading model explicit
- #190 feat(physics): sphere and capsule casts, sphere/capsule/box overlaps
- #191 feat(physics): game-defined collision layers by name
- #193 fix(ecs): require component registration before use

## 0.12.1 - 2026-11-27

**Highlight: a character under zero gravity moves freely, along every axis.**

### Changed

- **Free movement under zero gravity**: a character whose gravity is zero (its `Gravity`, or the world's without one)
  now moves at the whole `CharacterMove.velocity`, its part along up included, holds still without one, and doesn't
  stick to the floor, so it can lift off. Before, the part along up was dropped and vertical speed carried over from
  the last step, so a weightless character could only drift. A game gives one character free movement, for a fly or
  build mode, by setting a zero `Gravity` on it and removing it again.

## 0.12.0 - 2026-11-26

**Highlight: any number of point lights through clustered forward shading, with two new Game Targets, Farm and Signal
Room.**

### Added

- **Clustered forward point lights** (#136, ADR 0009): a scene can author any number of `PointLight`s. Each Frame the
  platform culls them to the camera, keeps the most important within a budget (512 visible, 64 per cluster) and lists
  them per cluster for `lighting.glsl`. `PointLight` gains `range`, derived from the attenuation terms when unset.
  Light counts, drops and cluster build time show in `RenderStats`, the profiler and the stats panel. The sandbox's
  Many Lights scene demonstrates it.
- **Script constants for reflected enums** (#128): `RegisterEnumConstantsForScripts` exposes an enum to scripts as
  `<Prefix>_<Name>` ints. `Projection_*`, `Motion_*`, `PathFollowMode_*`, `TextAlign_*` and `StackDirection_*` are
  registered, and `RigidBody`, `PathFollow`, `Label` and `Stack` reflect those members.
- **`ENABLE_REST_API` CMake option** (#141): `OFF` compiles the Flecs REST server out, and `InitializeRemoteAPI`
  becomes a logged no-op. CI's game artifacts build with it off, so a shipped game opens no debug port.
- **READMEs for the app and scene modules** (#129).
- **Farm 0.1.0** (#142): a farm life-sim on a deterministic procedural island (terrain, rivers, forests, villages and
  roads), with crops, NPC dialog and shops, game time, inventory and multi-slot saves.
- **Signal Room 0.1.0** (#143): the Room and its core loop: Operator movement, Items, Tickets and the Window, Stations,
  Radios and the Antenna Coupler, scoring and the Handler Chain, the HUD, and the Briefing card, results and Retry.

### Changed

- **The web build needs WebGL 2** (#136): an overlay triplet builds raylib for OpenGL ES 3, and the page shows a
  message in a browser without it.
- **One shader source for every target** (#136): shaders live in `assets/shaders/`, and the backend prepends the
  `#version` line and expands `#include`. A game shader in `glsl330/` or `glsl100/` moves up one folder and drops its
  `#version` line.
- **`Platform::SetLighting` takes the point lights as a span** and returns `LightingStats` (#136). `LightParams` no longer
  holds them.
- **`MotionType`, `PathFollowMode`, `TextAlign` and `StackDirection` lose their `uint8_t` underlying type** (#128), so
  the serializer reports real values.
- **Loaded meshes are instanced and frustum-culled** (#135): static opaque models batch into one instanced draw per
  sub-mesh and are culled by a bounding sphere from `Platform::MeshBounds`, which `FrustumCullRadius` overrides. A
  culled model casts no shadow.
- **Faster primitive enqueue** (#140): up to 10x less enqueue time in a world with many small tables.

### Fixed

- **An unknown camera `projection` warns** (#128), naming the value, the entity and the accepted names, then falls back
  to Perspective.
- **`lit_inst.vs` applies vertex colors** and keeps normals right under non-uniform scale (#135).

## 0.11.0 - 2026-11-22

**Highlight: a UI framework and event-driven scripting, with Crabnado 1.0 as the first game built on them.**

### Added

- **UI framework** (#111): `Image` widget with fit modes, atlas sub-rects and tint; `UIAnchor` anchored positioning
  resolved in `UILayout`; the `UICapture` singleton, so UI-owned pointer and keyboard input is withheld from gameplay.
- **`EventHost` for event-driven scripts** (#123): a named event table, ordered script slots, handlers checked at load,
  game commands queued from handlers and applied at a safe point, and `After()` timers. A throwing handler disables
  only its own script.
- **Script function calls** (#120, #123): `IScriptInstance` can list a script's functions and call one by name.
- **Crabnado 1.0.0** (#120): a three-Act campaign driven from `campaign.json` and `bosses.json`, bosses, and the wave
  ride, wind-up and charge-back enemy behavior.
- **Game Target versions**: every Game Target now declares `project(<name> VERSION ...)`, which `setup_game_target`
  turns into the `GAME_VERSION` define.

### Changed

- **Framework logging goes through `ecs::Log`** (#125, renamed from `WorldLog`); scripting, physics and level load
  were moved onto it.
- **Sandbox assets moved** (#126): the sandbox's levels, scripts, models, textures, AI and tilemap data now live in
  `games/sandbox/assets/`. The root `assets/` keeps only shaders, `config/profiling.json` and `audio/sfx/click.wav`.
  A game that read the old shared tileset or atlas needs its own copy.

### Fixed

- **A throwing script is disabled** (#122), instead of logging every frame. `self` in a script is its host entity, and
  `GetT`/`MutT` on a missing component warns once per entity and component.

## 0.10.0 - 2026-11-17

**Highlight: a translucent render pass and depth-tested 3D debug lines.**

- Render: a translucent pass for models and primitives (#100) and depth-tested 3D line drawing (#94).
- Physics: raycasts and body wireframes draw as 3D lines (#102). A change to an existing `RigidBody` or
  `CollisionShape` now applies to the live body.
- Level: a public JSON file-reference resolver and file-backed headless saves (#97).
- CI: a workflow cleans up PR caches so `main`'s longer-lived caches survive.

## 0.9.0 - 2026-11-15

**Highlight: physics raycasts.**

- Raycast queries with collision layers and character inner bodies (#87).
- A character's state restores for replay in one call (#88).

## 0.8.1 - 2026-11-14

- Docs: ADR-0006 brought up to date with Game Target discovery (#62).

## 0.8.0 - 2026-11-14

**Highlight: Game Targets, with Crabnado and Football as the first games beside the sandbox.**

- Build: every `games/<name>/CMakeLists.txt` is discovered by glob and the sandbox became a Game Target (#12). A game's
  own `assets/` layers over the shared root assets (#14).
- Games: the Crabnado game jam version landed (#26, tagged `crabnado-jam`), then the Football roguelike deckbuilder
  prototype (#55).
- Physics: static mesh colliders built from a model file (#15), a character body on Jolt `CharacterVirtual` (#16), two
  physics worlds with a `HeadlessPlatform` (#42), and replaying a single character for one tick (#52). Primitive
  colliders sit at their authored offset (#23).
- Render and animation: skeletal animation with GPU skinning (#20), point lights in the lit shaders (#19) and
  double-sided materials (#24).
- Engine: a fixed-step simulation (#51), a named logger per world (#48), cursor lock with input polled in `OnLoad`
  (#18), `InitializeRemoteAPI` that can ignore `FLECS_REST_PORT` (#43), and an owned handle for a path-less asset (#25).
- CI and tooling: vcpkg ports are cached and only changed targets build (#41), the backlog moved to GitHub issues (#38)
  and the vcpkg baseline was bumped (#54).

## 0.7.0 - 2026-10-27

**Highlight: CI builds every game, and Intel macOS gets presets.**

- CI builds every game under `games/` for Linux, Windows and WASM (#8).
- `macos-intel` and `macos-intel-test` presets set the MacPorts LLVM 20 toolchain for the C++23 engine (#9).

## 0.6.0 - 2026-10-23

**Highlight: orthographic camera and headless tooling.**

- Camera: an orthographic projection mode (#7).
- Headless: `NullPlatform` takes an asset directory so headless loads resolve real assets.
- Tooling: the Flecs API and MCP tools resolve a component's leaf name to its dot-path and can wait for the REST
  server; `tools/screenshot.ps1` captures a desktop window or a WASM build.

## 0.5.0 - 2026-10-17

**Highlight: CI runs the unit tests on every PR.**

- CI adds the GoogleTest step (`desktop-test` and `ctest`) to the build workflow (#6).
- Agent rules for `Load()` initialization order and post-merge test-count verification.

## 0.4.0 - 2026-10-14

**Highlight: GoogleTest integration and the project's domain docs.**

- GoogleTest set up for unit tests (#5), plus a glossary and five ADRs.
- Build presets, and a fix to the sandbox WASM deploy script. A script UI button is parented correctly.

## 0.3.0 - 2026-10-11

**Highlight: the module set grows: noise, dialog, AI, pathfinding, profiling and UI widgets.**

- New modules: noise generation and sampling, dialog, graph, AI and pathfinding, and profiling with a Tracy connection
  plus a stats panel and viewer (#3).
- UI is split into smaller files by scope and gains more widgets.
- Level: JSON levels load from a string, and a tilemap serializer was added.
- Tests: a scene equivalence test, and a natvis helper for the debugger.

## 0.2.0 - 2026-09-13

**Highlight: most modules refactored to idiomatic declarative Flecs patterns.**

- Level and script demos reworked to match, with expanded `demo.level.json` and a tilemap player level.

## 0.1.1 - 2026-09-07

- Core: `LoadJsonDirectory` for JSON utilities, and probability and weighted-pick helpers on `RngState`.

## 0.1.0 - 2026-08-18

**Highlight: the initial project: Raylib, Flecs and CMake with vcpkg.**
