# Image tests

`render_image_test` checks the WebGPU Renderer's pixels (render phase 2, #149 section 10). It is built only with
`ENGINE_RENDERER=webgpu`: by the `desktop-test-webgpu` preset, where ctest runs it with the engine tests, and by
`wasm-webgpu`, where CI runs it in headless Chrome.

- **Goldens**: small synthetic `RenderFrame`s (`golden_frames.cpp`), one feature each, drawn offscreen
  (`gfx::Surface::Offscreen`), read back and compared with the PNGs in `goldens/`. No world, game time or logic.
- **Sandbox smoke tests** (`sandbox_smoke_test.cpp`): each Sandbox scene loads in a headless world, draws 30 Frames,
  raises no WebGPU error and leaves an image that isn't black. Sandbox's scene sources are compiled into the test
  and its assets are copied beside it.
- The comparison and the adapter check have their own tests in the same exe.

## Adapters

The tests draw on a software adapter, picked by name and checked by vendor and device ID, never by adapter type
(`test_gpu.cpp`):

| `--adapter=` | Where | How it is picked | Checked by |
|---|---|---|---|
| `warp` (Windows default) | Windows legs | DXGI's WARP LUID, chained into the adapter request | vendor `0x1414`, device `0x008c` |
| `lavapipe` (Linux default) | Linux legs (`mesa-vulkan-drivers`) | `VK_DRIVER_FILES` set to Mesa's `lvp_icd` when unset | vendor `0x10005` (Mesa), device `0` |
| `swiftshader` (web default) | wasm leg, headless Chrome | `--use-webgpu-adapter=swiftshader` | the browser's vendor `google`, architecture `swiftshader` (no IDs on the web) |
| `gpu` | local only | the high-performance adapter | nothing: for measuring and local looks |

## Tolerance

One golden serves every adapter, compared within `kTolerance` (`harness.hpp`): a pixel is over it when any channel
differs by more than `channel`, and the image matches while at most `share` of its pixels are over.

MEASUREMENT

## Running

```bash
# Desktop, after cmake --build --preset desktop-test-webgpu-release
ctest --preset desktop-test-webgpu-release -R 'Golden|SandboxSmoke|ImageCompare|AdapterCheck'
build/desktop-test-webgpu/tests/render_images/Release/render_image_test.exe [--adapter=warp|gpu] [--gtest_filter=...]

# Web, after cmake --build --preset wasm-webgpu-release --target render_image_test
node tools/render_image_web.mjs build/wasm-webgpu/tests/render_images/Release <out dir> [--filter <gtest filter>]
```

Every run writes what it drew to `build/desktop-test-webgpu/render_image_output/<adapter>/<name>.actual.png` (on the
web, to the driver's out dir). A golden that fails adds `<name>.golden.png`, `<name>.diff.png` (red: over the
tolerance; yellow: differs within it) and a row in `summary.md`. CI uploads the folder as `render-images-<os>` (or
`render-images-web`) and puts the table in the step summary.

## Regenerating goldens

Goldens come from the reference adapter, REFERENCE. After a change that is meant to move pixels:

```bash
render_image_test.exe --adapter=REFERENCE_FLAG --update-goldens --gtest_filter='Frames/Golden.*'
```

REGEN_NOTE Look at the new PNGs before committing them, and say in the PR what changed and why.

A new golden is a builder in `golden_frames.cpp`'s `kGoldens` table (one feature, a few draws) and its PNG.
