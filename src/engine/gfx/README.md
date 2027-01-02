# gfx

The engine's thin layer over WebGPU (ADR 0011): GPU start-up, the window's surface, GPU timestamps, the
surface shaders' fixed layout, and shader compiling. Include it through `gfx.hpp`. `shaders/` and `startup/` are CPU
only; code that needs no GPU includes their indexes, `shaders/shaders.hpp` and `startup/startup.hpp`. The engine includes `webgpu/webgpu_cpp.h` and `webgpu.h` only,
never `dawn/native/*`, so the same code builds on Dawn and on the browser's WebGPU (emdawnwebgpu). `shaders/` is built
into the headless `engine_lib`; the rest of `gfx`, `startup/` included, into `engine_presentation` (ADR 0015).

## Structure

| File | Purpose |
|---|---|
| `gpu.hpp/.cpp` | `Gpu` (instance, adapter, device, queue), `StartGpu`, `RestartGpu`, `RequestSoftwareAdapter`, and device loss (`DeviceLostReason`, `ForceDeviceLoss`). |
| `startup/adapter_choice.hpp/.cpp` | `ChooseAdapter`: hardware first, else WARP or lavapipe by backend and ID, else none. CPU only. |
| `startup/gpu_messages.hpp/.cpp` | The player-facing sentences when there is no usable GPU or it stopped working. CPU only. |
| `startup/device_loss_policy.hpp/.cpp` | `DeviceLossPolicy`: when to try for a new device after a loss, and when to give up. CPU only. |
| `surface.hpp/.cpp` | `Surface`: a window's surface, sized and paced by the window, drawn into by the Renderer. |
| `gpu_timer.hpp/.cpp` | `GpuTimer`: GPU time per pass, read back Frames later without waiting. |
| `shader_build.hpp/.cpp` | `ShaderBuild` and `PipelineBuild`: a module or pipeline being made, its result checked without waiting. |
| `surface_layouts.hpp/.cpp` | The fixed bind group layouts, the rigid vertex layout, a surface pipeline per key and the magenta fallback. |
| `shaders/shader_source.hpp/.cpp` | `ShaderSource`: source spliced from generated text and files (`#include`), with a line map. |
| `shaders/shader_manifest.hpp/.cpp` | `shaders.json`, each surface shader's valid variants and their `const` prelude. |
| `shaders/surface_pipeline_key.hpp` | `SurfacePipelineKey` and `SurfaceRaster`: what tells one surface pipeline from another. |
| `shaders/surface_source.hpp/.cpp` | `ComposeSurfaceSource`: one variant's whole source, in the order the engine composes it. |

The handles are `webgpu_cpp.h`'s, which count references and release on destruction, so they are the RAII wrappers:
gfx adds none of its own.

## Start-up

`RunApp` opens the `window::SdlWindow`, calls `StartGpu`, then `SdlWindow::AttachGpu` (which makes the `Surface`), and
gives the `Gpu` and the window's `Surface` to the `render::WebGpuRenderer`, inside the `render::RecoveringRenderer`
("Device loss" below).

- **Desktop**: a device on an instance with `TimedWaitAny` (`Gpu::timed_wait`), so `PipelineBuild::Wait` can wait for
  an asynchronous pipeline. One log line names the GPU and its backend; the backend type (`WGPUBackendType`) appears
  only in `gpu.cpp`. Validation errors are logged as `[error] WebGPU validation error: …`; a lost device is told to
  `DeviceLostReason` ("Device loss" below).
- **The adapter** (`ChooseAdapter`, a pure function over what Dawn offered): Dawn's high-performance adapter if it is a
  hardware GPU; else the software adapter from `RequestSoftwareAdapter` (WARP by its LUID on Windows, Vulkan's fallback
  adapter, lavapipe, on Linux), told by backend and vendor and device ID, never by adapter type alone. Before a software
  adapter `RunApp` asks the player every launch, with `SDL_ShowMessageBox`: **Run anyway** or **Quit** (the default and
  Escape's, exit 1). Running on it logs one `[warning] Running on <adapter>, a software adapter…`, and the debug UI's
  System Stats panel shows `GPU: <adapter> (software, slow)`. No adapter at all: an error box and exit 1. The sentences
  are in `startup/gpu_messages.hpp`. Nothing is asked when `CI` is set (the run takes the software adapter), and tests
  never call `StartGpu` on desktop: they pick their adapter (`tests/support/null_gpu.hpp`,
  `tests/render_images/test_gpu.cpp`). `ENGINE_NO_HARDWARE_GPU` set to anything leaves hardware GPUs out, to try the
  software path on a PC that has one.
- **Web**: `tools/wasm_webgpu.js` (a `--pre-js` of every web build) asks for the device while the wasm downloads and
  holds `main` back until it has one, so nothing waits inside a Frame and no Asyncify is needed. It checks a secure
  context, `navigator.gpu`, an adapter, the adapter's core limits and `requestDevice`; at the first that fails the page
  says why in one sentence (its `MESSAGES`, the web's copy of the strings table), one `console.error` names the step,
  the adapter and the short limit, and `main` never runs. There is no software fallback on the web. The page logs
  errors to the console, tells the engine of a lost device (`Module.webgpuLost`), and gives the adapter's vendor and
  architecture for the GPU line.

## Device loss

A lost device (a driver reset, a GPU process crash) is recovered without anything on screen (#149, section 9). Each
Frame the `render::RecoveringRenderer` asks `DeviceLostReason`; once it says lost, it drops the `WebGpuRenderer` and
asks `RestartGpu` for a new device, and `RunApp` attaches it to the window and makes a new `WebGpuRenderer`, which
uploads every Asset again from the asset list (ADR 0012). No Frame is drawn in between, so the window keeps its last
image, and the world keeps ticking. One `[warning] [render] The GPU device was lost (<reason>); recovered on a new one in
<n> ms` says so.

- **Desktop**: the device's lost callback writes `Gpu::loss`; a device destroyed at shutdown or its callback canceled
  isn't a loss and writes nothing, so shutdown logs nothing. `RestartGpu` is `StartGpu` again, on the same kind of
  adapter: software only when the game already ran on it, never a switch to software mid-game.
- **Web**: the page watches the device it gave (`device.lost`) and sets `Module.webgpuLost`; any reason counts, since
  the engine never destroys its device. `RestartGpu` asks the page for a new one (`Module.restartWebGpu`), which comes a
  Frame or more later.
- **Giving up** (`DeviceLossPolicy`, a pure function of the loss and attempt times): the first attempt is at once, a
  failed one waits about 1 s before the next, and the third failed attempt gives up, as do more than 3 losses in 60 s.
  Rendering then stops for good, without a crash, and nothing is saved: the web shows "Graphics stopped working. Reload
  the page to try again." in place of the game and stops the main loop; the desktop shows an error box ("Graphics stopped
  working. (reason)", not when `CI` is set) and exits 1. The sentences are in `startup/gpu_messages.hpp`.
- **Trying it**: `ForceDeviceLoss` loses the device on purpose (Dawn's `ForceLoss`, the web device's `destroy()`). Set
  the `render::DeviceLossDrill` singleton's `losses` through the Remote API: 1 recovers once, 4 or more give up. On the
  web, `Module.webgpuDevice.destroy()` from the console does the same.

The one optional feature asked for is `timestamp-query`, where the adapter has it (the page asks for it too). On desktop
Dawn's `timestamp_quantization` toggle is off, so times aren't rounded; a browser rounds them to 100 us. Code that
wants a feature asks the device (`HasFeature`) and works without it.

## Surface

`Surface::Configure` takes the window's size in pixels and whether to wait for the display: VSync waits (Fifo); Capped
and Uncapped show each Frame at once (Immediate, else Mailbox, else Fifo). A browser always waits. Its format is the
first 8-bit non-sRGB one the surface offers, so colors reach the screen as written. `Acquire` returns
null when there is nothing to draw into this Frame (a minimized window, a surface that needed configuring again), and
`Present` then does nothing.

`Surface::Offscreen` makes a surface with no window: an `RGBA8Unorm` texture that `Acquire` always returns and that
can be copied from, so a Frame can be drawn and read back. The image tests (`tests/render_images/`) draw into one.

## GPU timestamps

`GpuTimer` gives each timed pass a begin and end timestamp (`timestampWrites`, from `TimePass(name)`). Passes that run
one after another can be timed as one row, `TimePass(name, index, count)`: the first writes the begin and the last the
end. A Frame times up to 16 rows; the first pass past that is logged, once. After the last pass, `Resolve` copies the
Frame's timestamps into one of 3 readback buffers, `Submitted` starts mapping it, and the map completes in a later
`Instance::ProcessEvents`. `TakeLatest` returns the newest Frame that came back, up to 3 Frames after it was drawn
(usually 2). `Coarse()` says whether the times are rounded (a browser's, to 100 us). When all 3 buffers are still on
their way, the Frame goes untimed: readback never stalls a Frame. There are no Tracy GPU zones.

The `WebGpuRenderer` puts each Frame's result in `RenderStats` (`gpu_timing`: not supported, precise or coarse;
`gpu_passes`), which the render module plots as `gpu/<pass>` in ms and the debug UI's GPU Timings panel shows
(`src/engine/debug/README.md`). Without `timestamp-query` nothing is timed. Pass costs are judged on native Dawn. The
rows are `skinning` (only when a pose moved), `sun shadows` (every cascade, only when the sun casts), `depth prepass` (only when
`RenderSettings` turns it on), `scene` (opaque
shapes, 3D lines, translucent shapes), `bloom` (its whole chain as one row) and `output` (the tone map onto the surface, the 2D list and the debug UI).

## Bind groups

Every surface shader's pipelines share one layout (`MakeSurfaceLayouts`), within WebGPU's core limits:

| Group | Holds |
|---|---|
| 0, frame/view | One uniform buffer holding every view (the camera's, then each shadow map's), picked by dynamic offset: view-projection, eye, viewport, the directional light, the environment's intensity and diffuse SH9, the cluster grid, the number of cascades and whether to tint by them, the exposure. |
| 1, pass | The 9 engine textures (shadow cascades and atlas, environment x3, probes x3, AO), all but the cascades, the atlas, the environment's specular cube and its BRDF table 1x1 dummies until their passes come, so the layout never changes; a trilinear sampler and a comparison sampler; storage for the point lights, the cluster ranges, the cluster light indices (`u32`) and the shadow maps (matrix, texel size, depth, place in the atlas). A compute pass can bind what a shadow lookup reads: group 0, the cascades, the atlas, the comparison sampler and the shadow maps. |
| 2, material | One layout per surface shader, generated from its manifest entry (`MakeMaterialLayout`): a storage buffer of material blocks, 256 bytes apart, then a texture and sampler per PBR map (unless `"pbr_maps": false`) and per texture of its own, 7 at most. |
| 3, per draw | A storage buffer of model matrix, normal matrix and material slot, indexed by `instance_index`: every draw is instanced, a single one with a count of 1. The slot picks each instance's block of group 2, so draws whose materials differ but bind the same textures share one draw call. |

Storage buffers: 6 of 8 in the fragment stage, 2 of 8 in the vertex stage; sampled textures: at most 9 + 7 of 16.
`assets/shaders/wgsl/bindings.wgsl` and `MaterialDeclarations` declare the same bindings; change them together. The vertex layout is rigid: position, normal, uv0,
color0 and tangent, each in its own buffer (5 of WebGPU's default 8). Depth is reversed-Z `depth32float` (cleared to 0, compare `greater`); color is
`rgba16float`.

## Pipelines

`BuildSurfacePipeline` makes the pipeline a `SurfacePipelineKey` names: the surface shader (0 for the standard one, else
its shader Asset), its variant (pass kind and flags), the raster state (cull and winding), the sample count, the depth
bias and whether a depth prepass came before (`prepassed`). The
pass kind stands for the blend and depth state: opaque writes depth with no blending, or after a prepass tests for `equal`
depth and writes none; translucent blends by source
alpha and tests depth without writing it; depth-only writes depth with no color target. The vertex layout and the target formats have one value each this
phase, so they aren't in the key. The Renderer's pipeline cache and warm-up are in
`src/engine/render/webgpu/surface_pipelines.hpp` and `src/engine/render/pipeline_warm_up.hpp`.

## Shaders

The engine's WGSL is in the root assets' `shaders/wgsl/`, beside its manifest, `shaders.json`; a game's surface shaders
are in its own assets, beside its own `shaders.json`. A manifest lists each surface shader with its own flags (at most
4), textures (3 beside the PBR maps, 7 with `"pbr_maps": false`) and params (`f32`, `vec2` to `vec4`, `color`, with
defaults; `ManifestParam::offset` is each one's place in the material block, after the engine's `color`,
`emissive`, `alpha_cutoff`, `metallic`, `roughness`, `normal_scale` and `occlusion_strength`). `MaterialDeclarations` generates the material group from an entry, so a file reads `tex_<name>`,
`samp_<name>` and `material.<name>` and never names a binding; `ValidVariants` gives every combination with the engine's flags
(`ALPHA_MASK`, `UNLIT`) for each pass kind: opaque and translucent, 4 each, and depth-only, 2 (`UNLIT` changes nothing
in it). Translucent keeps `ALPHA_MASK`, so a
see-through cutout keeps its holes. A variant's source is `ComposeSurfaceSource`'s: a prelude of WGSL `const` flags,
then `bindings.wgsl`, `surface.wgsl` (the contract, ADR 0013), the generated material group, `material.wgsl` (the
standard material, `standard_surface()`, left out without the PBR maps), the shader's own file, a no-op
`vertex_offset` when it declares none, and the pass file (`opaque.wgsl`; translucent shades the same way, so it uses
it too, and blending and depth write are pipeline state). Depth-only shares opaque's compiled module, so its vertices
land exactly where opaque's do: `vs_main` alone, or with `fs_depth_only` for a cutout.

`ShaderBuild` compiles a source and reads its compilation info. `PipelineBuild` makes a pipeline one of two ways
(`PipelineMode`): `Sync` (`CreateRenderPipeline` in an error scope), whose pipeline a draw can use at once, or `Async`
(`CreateRenderPipelineAsync`), whose pipeline exists once it is `Ready`; `Usable()` says which applies. A compute
pipeline is always `Sync`. One refused pipeline voids the whole submission that used it, so most steps wait for `Ready`. Both are checked
with `WaitAny` at a timeout of 0, so nothing waits: Dawn answers at once, a browser a Frame or so later (`Pending` until
then). A compile error is logged as `[gfx] <file>:<line>:<column>: <message>`, the line found
through the source's line map; the build is `Failed`, and the Renderer draws what used it with the fallback, magenta.
The game keeps running.

`surface_shaders_test` compiles every entry of every manifest (the engine's and each game's in the build) in every
combination on Dawn's Null device and builds its pipelines on the fixed layouts and its material group in every raster
state, which checks them against the core limits. It also compiles each
surface alone (`ComposeSurfaceAlone`: no bindings, no pass), so one that reads the camera, lights or per-draw data fails:
that is the purity check. The alpha mask tests `SurfaceOut.coverage` (the texture's alpha),
so vertex and material alpha stay opacity.

The test also compiles the Renderer's own steps, `lines.wgsl`, `output.wgsl`, `environment.wgsl`, `sky.wgsl`, `bloom.wgsl`, `shadow_atlas_view.wgsl`, `shadow_clear.wgsl` and the skinning
pass's compute shader `skinning.wgsl`, and builds a pipeline asynchronously.

Not yet here: the transient texture pool.
