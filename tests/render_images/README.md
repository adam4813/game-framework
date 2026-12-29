# Image tests

`render_image_test` checks the WebGPU Renderer's pixels (render phase 2, #149 section 10). The
`desktop-test` preset builds it, and ctest runs it with the engine tests; the `wasm` preset builds it too, and CI runs
that one in headless Chrome.

- **Goldens**: small synthetic `RenderFrame`s (`golden_frames.cpp`), one feature each, drawn offscreen
  (`gfx::Surface::Offscreen`), read back and compared with the PNGs in `goldens/`. No world, game time or logic.
- **The depth prepass** (`depth_prepass_test.cpp`): every golden's Frame, and one of cutouts that a `vertex_offset` moves,
  is drawn with and without it, and no pixel may differ. It needs no golden, so it runs on macOS's GPU too.
- **Sandbox smoke tests** (`sandbox_smoke_test.cpp`): each Sandbox scene loads in a headless world, draws 30 Frames,
  raises no WebGPU error, stops no script (one that doesn't compile or throws) and leaves an image that isn't black. Sandbox's scene sources are compiled into the test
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
| `gpu` (macOS default) | local only | the high-performance adapter | nothing: for measuring and local looks |

Metal has no software adapter, so on macOS ctest runs everything but the goldens, on the GPU. Its texture filtering puts
`rough` and `derivatives_normals` over the tolerance, as on any GPU, and `lines` has no golden for one. Run them by hand
to look at (`render_image_test --gtest_filter='Frames/Golden.*'`).

## Tolerance

One golden serves every adapter, compared within `kTolerance` (`harness.hpp`): a pixel is over it when any channel
differs by more than `channel`, and the image matches while at most `share` of its pixels are over. The tolerance is
`channel` 8 and `share` 0.5%, set from this measurement (#289): the share of pixels over 8 against WARP, with the
largest channel difference in brackets.

| Golden | lavapipe | SwiftShader | RTX 3080 Ti (local, not in CI) |
|---|---|---|---|
| rough | 0.03% (57) | 0.22% (57) | 4.44% (81) |
| depth_msaa_edges | 0% (0) | 0.22% (89) | 0% (1) |
| texture_filtering | 0% (2) | 0.08% (195) | 0% (2) |
| derivatives_normals | 0.02% (42) | 0.23% (111) | 2.59% (115) |
| translucent_order | 0% (1) | 0.04% (21) | 0% (1) |
| lines | 9.41% (116) | 9.40% (116) | 0.73% (63) |

The software adapters agree to within 0.23%, so the 0.5% limit leaves twice the worst case. What differs is a few
edge pixels (MSAA coverage, a texel at a mip boundary). WARP and lavapipe nearly match on every frame but `lines`,
and each adapter is repeatable bit for bit. A hardware GPU picks mip levels differently and misses the tolerance on
the mipmapped frames; it is for local looks only.

**Lines keep a golden per adapter** (`lines.<adapter>.png`, `GoldenFrame::per_adapter`). WebGPU doesn't pin down
which pixels a 1-pixel line covers: each software adapter puts its lines a pixel over from the others (lavapipe vs
SwiftShader 0.75%, both vs WARP 9.4%), and no tolerance absorbs that without making the golden meaningless.

## Running

```bash
# Desktop, after cmake --build --preset desktop-test-release
ctest --preset desktop-test-release -R 'Golden|SandboxSmoke|ImageCompare|AdapterCheck'
build/desktop-test/tests/render_images/Release/render_image_test.exe [--adapter=warp|gpu] [--gtest_filter=...]

# Web, after cmake --build --preset wasm-release --target render_image_test
node tools/render_image_web.mjs build/wasm/tests/render_images/Release <out dir> [--filter <gtest filter>]
```

Every run writes what it drew to `build/desktop-test/render_image_output/<adapter>/<name>.actual.png` (on the
web, to the driver's out dir). A golden that fails adds `<name>.golden.png`, `<name>.diff.png` (red: over the
tolerance; yellow: differs within it) and a row in `summary.md`. CI uploads the folder as `render-images-<os>` (or
`render-images-web`) and puts the table in the step summary. ctest empties the folder first (the
`render_image_output_clean` fixture) and the web driver drops an old `summary.md`, so the table is this run's; the
exe run by hand appends to it. The web driver collects the files after a timeout too.

## Regenerating goldens

Shared goldens come from the reference adapter, WARP (`kReferenceAdapter`): the other two sit closest to it. After a
change that is meant to move pixels, on Windows:

```bash
render_image_test.exe --adapter=warp --update-goldens --gtest_filter='Frames/Golden.*'
```

On any other adapter `--update-goldens` writes only the per-adapter goldens (`lines.<adapter>.png`) and skips the
shared ones. The lavapipe and SwiftShader goldens come from CI: take `lines.actual.png` from the failing leg's
`render-images-ubuntu-latest` or `render-images-web` artifact (locally, the web driver's out dir) and commit it as
`lines.<adapter>.png`. Look at the new PNGs before committing them, and say in the PR what changed and why.

A new golden is a builder in `golden_frames.cpp`'s `kGoldens` table (one feature, a few draws) and its PNG.
