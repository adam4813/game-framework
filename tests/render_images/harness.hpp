#pragma once

// What every image test shares: the command line, the one GPU, drawing a Frame offscreen until it settles, and the
// report a failure leaves for CI.

#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

#include "engine/gfx/gfx.hpp"
#include "engine/render/render.hpp"
#include "image_compare.hpp"
#include "test_gpu.hpp"

namespace render_images {

// One golden for every adapter, within this tolerance (measured in the first image-test PR, #289: see README.md).
inline constexpr Tolerance kTolerance{.channel = 8, .share = 0.005};
// The adapter the shared goldens are drawn on (--update-goldens elsewhere writes only per-adapter goldens).
inline constexpr AdapterKind kReferenceAdapter = AdapterKind::Warp;

// Where a golden's PNG is: `<goldens>/<name>.png`, or `<goldens>/<name>.<adapter>.png` for a per-adapter one.
[[nodiscard]] std::filesystem::path GoldenPath(std::string_view name, bool per_adapter);

// The image tests' command line, after GoogleTest took its own flags:
//   --adapter=warp|lavapipe|swiftshader|gpu  the adapter to draw on (default: DefaultAdapter())
//   --update-goldens                          write each golden from this run instead of comparing
//   --goldens=<dir>                           where the golden PNGs are (default: the source tree's, or /goldens)
//   --out=<dir>                               where actual, golden and diff PNGs and summary.md go
//   --assets=<dir>                            the asset directory: the engine's shaders and Sandbox's assets
struct Options {
	AdapterKind adapter{DefaultAdapter()};
	bool update_goldens{false};
	std::filesystem::path goldens;
	std::filesystem::path out;
	std::filesystem::path assets;
};

// Reads the options from what GoogleTest left of the command line. Fails with the bad argument.
[[nodiscard]] std::expected<Options, std::string>
ParseOptions(int argc, char** argv, std::filesystem::path defaults_from);
void SetOptions(Options options);
[[nodiscard]] const Options& GetOptions();

// The GPU every test draws on, started on the first call. Fails the calling test (and returns null) when there's none.
[[nodiscard]] const TestGpu* SharedGpu();
// Closes the shared GPU. Call it before main returns: closing the device waits for the pipelines still compiling on
// Dawn's threads. Left to static teardown, a compile can outlive the driver's own statics and crash after the tests
// passed.
void ReleaseSharedGpu();

// Draws Frames with `renderer` until one leaves nothing out (RenderStats::draws_skipped is 0: a browser compiles
// shaders a Frame or more later), then reads that Frame's image back from `surface`. `before_each` runs before each
// Render (a world's Step, say) and gives the Frame to draw. Waits by time (kGpuTimeout), not by a count of Frames:
// a browser draws many Frames while it compiles.
[[nodiscard]] std::expected<Image, std::string> DrawUntilComplete(
	const engine::gfx::Gpu& gpu,
	engine::gfx::Surface& surface,
	engine::render::IRenderer& renderer,
	const std::function<const engine::render::RenderFrame&()>& before_each
);

// Writes `<out>/<adapter>/<name>.actual.png`: every run keeps what it drew, for measuring tolerances and for a
// reviewer.
void KeepActual(std::string_view name, const Image& actual);

// Writes a failed golden's golden and diff PNGs beside its actual (`<name>.golden.png`, `<name>.diff.png`) and adds a
// row for it to `<out>/summary.md`, the table CI puts in the step summary. Call KeepActual first.
void ReportMismatch(std::string_view name, const Image& actual, const Image* golden, const Comparison& comparison);

} // namespace render_images
