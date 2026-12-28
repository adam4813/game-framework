# gfx

The WebGPU build's thin layer over WebGPU (render phase 2, #149): GPU start-up and the window's surface. Built only with
`ENGINE_RENDERER=webgpu` (the `*-webgpu` presets). The engine includes `webgpu/webgpu_cpp.h` and `webgpu.h` only,
never `dawn/native/*`, so the same code builds on Dawn and on the browser's WebGPU (emdawnwebgpu).

## Structure

| File | Purpose |
|---|---|
| `gpu.hpp/.cpp` | `Gpu` (instance, adapter, device, queue) and `StartGpu`. |
| `surface.hpp/.cpp` | `Surface`: a window's surface, sized and paced by the window, drawn into by the Renderer. |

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

No optional feature is asked for yet. A pass that wants one (`timestamp-query`, say) queries the adapter first and
works without it.

## Surface

`Surface::Configure` takes the window's size in pixels and whether to wait for the display: VSync waits (Fifo); Capped
and Uncapped show each Frame at once (Immediate, else Mailbox, else Fifo). A browser always waits. Its format is the
first 8-bit non-sRGB one the surface offers, so colors reach the screen as written, as raylib's do. `Acquire` returns
null when there is nothing to draw into this Frame (a minimized window, a surface that needed configuring again), and
`Present` then does nothing.

Not yet here: the transient texture pool, shader loading and caches, and GPU timestamps arrive with the first pass that
uses them.
