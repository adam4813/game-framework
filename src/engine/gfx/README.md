# gfx

The WebGPU build's thin layer over WebGPU (render phase 2, #149): GPU start-up and the window's surface. Built only with
`ENGINE_RENDERER=webgpu` (the `*-webgpu` presets). The engine includes `webgpu/webgpu_cpp.h` and `webgpu.h` only,
never `dawn/native/*`, so the same code builds on Dawn and on the browser's WebGPU (emdawnwebgpu).

## Structure

| File | Purpose |
|---|---|
| `gpu.hpp/.cpp` | `Gpu` (instance, adapter, device, queue) and `StartGpu`. |
| `surface.hpp/.cpp` | `Surface`: a window's surface, sized and paced by the window, drawn into by the Renderer. |
| `gpu_timer.hpp/.cpp` | `GpuTimer`: GPU time per pass, read back Frames later without waiting. |

The handles are `webgpu_cpp.h`'s, which count references and release on destruction, so they are the RAII wrappers:
gfx adds none of its own.

## Start-up

`RunApp` opens the `window::SdlWindow`, calls `StartGpu`, then `SdlWindow::AttachGpu` (which makes the `Surface`), and
gives the `Gpu` and the window's `Surface` to the `render::WebGpuRenderer`.

- **Desktop**: Dawn's high-performance adapter and a device on it. One log line names the GPU and its backend; the
  backend type (`WGPUBackendType`) appears nowhere else. Validation errors are logged as `[error] WebGPU validation
  error: …`, and a lost device as `[error] WebGPU device lost: …`. No GPU: `RunApp` logs why and exits with 1.
- **Web**: `tools/wasm_webgpu.js` (a `--pre-js` of the WebGPU build) asks for the device while the wasm downloads and
  holds `main` back until it has one, so nothing waits inside a Frame and no Asyncify is needed. Without WebGPU, the
  page says why in one sentence and `main` never runs. The page logs errors and loss to the console.

The one optional feature asked for is `timestamp-query`, where the adapter has it (the page asks for it too). On desktop
Dawn's `timestamp_quantization` toggle is off, so times aren't rounded; a browser rounds them to 100 us. Code that
wants a feature asks the device (`HasFeature`) and works without it.

## Surface

`Surface::Configure` takes the window's size in pixels and whether to wait for the display: VSync waits (Fifo); Capped
and Uncapped show each Frame at once (Immediate, else Mailbox, else Fifo). A browser always waits. Its format is the
first 8-bit non-sRGB one the surface offers, so colors reach the screen as written, as raylib's do. `Acquire` returns
null when there is nothing to draw into this Frame (a minimized window, a surface that needed configuring again), and
`Present` then does nothing.

## GPU timestamps

`GpuTimer` gives each timed pass a begin and end timestamp (`timestampWrites`, from `TimePass(name)`). After the last
pass, `Resolve` copies the Frame's timestamps into one of 3 readback buffers, `Submitted` starts mapping it, and the
map completes in a later `Instance::ProcessEvents`. `TakeLatest` returns the newest Frame that came back, up to 3
Frames after it was drawn (usually 2). `Coarse()` says whether the times are rounded (a browser's, to 100 us). When all 3 buffers are still on their way, the Frame goes untimed: readback never stalls a
Frame. There are no Tracy GPU zones.

The `WebGpuRenderer` puts each Frame's result in `RenderStats` (`gpu_timing`: not supported, precise or coarse;
`gpu_passes`), which the render module plots as `gpu/<pass>` in ms and the debug UI's GPU Timings panel shows
(`src/engine/debug/README.md`). Without `timestamp-query` nothing is timed. Pass costs are judged on native Dawn. Today
there is one pass, `surface` (the clear and the debug UI).

Not yet here: the transient texture pool, and shader loading and caches, arrive with the first pass that uses them.
