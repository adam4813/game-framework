#include "harness.hpp"

#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <optional>
#include <utility>

#include <gtest/gtest.h>

#include "readback.hpp"

namespace render_images {

namespace {

std::optional<Options> g_options;
std::optional<std::expected<TestGpu, std::string>> g_gpu; // unset until the first SharedGpu

std::filesystem::path AdapterOut() { return GetOptions().out / std::string(AdapterName(GetOptions().adapter)); }

std::optional<std::string_view> Value(const std::string_view argument, const std::string_view flag) {
	if (argument.starts_with(flag) && argument.size() > flag.size() && argument[flag.size()] == '=') {
		return argument.substr(flag.size() + 1);
	}
	return std::nullopt;
}

} // namespace

std::expected<Options, std::string> ParseOptions(const int argc, char** argv, std::filesystem::path defaults_from) {
	Options options;
	options.goldens = RENDER_GOLDENS_DIR;
	options.out = RENDER_IMAGE_OUTPUT_DIR;
	options.assets = std::move(defaults_from) / "assets";
	for (int i = 1; i < argc; ++i) {
		const std::string_view argument = argv[i];
		if (argument == "--update-goldens") {
			options.update_goldens = true;
		}
		else if (const auto adapter = Value(argument, "--adapter")) {
			const auto kind = ParseAdapter(*adapter);
			if (!kind) {
				return std::unexpected(
					std::format("unknown adapter '{}': warp, lavapipe, swiftshader or gpu", *adapter)
				);
			}
			options.adapter = *kind;
		}
		else if (const auto goldens = Value(argument, "--goldens")) {
			options.goldens = *goldens;
		}
		else if (const auto out = Value(argument, "--out")) {
			options.out = *out;
		}
		else if (const auto assets = Value(argument, "--assets")) {
			options.assets = *assets;
		}
		else {
			return std::unexpected(std::format("unknown argument '{}'", argument));
		}
	}
	return options;
}

void SetOptions(Options options) { g_options = std::move(options); }

const Options& GetOptions() {
	if (!g_options) {
		g_options.emplace();
	}
	return *g_options;
}

const TestGpu* SharedGpu() {
	if (!g_gpu) {
		g_gpu = StartTestGpu(GetOptions().adapter);
		if (*g_gpu) {
			const TestGpu& started = **g_gpu;
			const AdapterIdentity& id = started.identity;
			std::printf(
				"[image tests] drawing on %s: %s (vendor %#06x device %#06x)\n",
				std::string(AdapterName(started.kind)).c_str(),
				id.description.c_str(),
				id.vendor_id,
				id.device_id
			);
		}
	}
	if (!*g_gpu) {
		ADD_FAILURE() << "no GPU to draw on: " << g_gpu->error();
		return nullptr;
	}
	return &**g_gpu;
}

void ReleaseSharedGpu() { g_gpu.reset(); }

std::expected<Image, std::string> DrawUntilComplete(
	const engine::gfx::Gpu& gpu,
	engine::gfx::Surface& surface,
	engine::render::IRenderer& renderer,
	const std::function<const engine::render::RenderFrame&()>& before_each
) {
	const auto deadline = std::chrono::steady_clock::now() + kGpuTimeout;
	int frames = 0;
	while (std::chrono::steady_clock::now() < deadline) {
		renderer.Render(before_each());
		++frames;
		if (renderer.Stats().draws_skipped == 0) {
			return ReadTexture(gpu, surface.Acquire());
		}
		PumpGpu(gpu); // lets a browser finish compiling
	}
	return std::unexpected(
		std::format(
			"every Frame left draws out for {} s ({} Frames): a shader or pipeline failed?",
			kGpuTimeout.count(),
			frames
		)
	);
}

std::filesystem::path GoldenPath(const std::string_view name, const bool per_adapter) {
	if (per_adapter) {
		return GetOptions().goldens / std::format("{}.{}.png", name, AdapterName(GetOptions().adapter));
	}
	return GetOptions().goldens / std::format("{}.png", name);
}

void KeepActual(const std::string_view name, const Image& actual) {
	WritePng(AdapterOut() / std::format("{}.actual.png", name), actual);
}

void ReportMismatch(
	const std::string_view name,
	const Image& actual,
	const Image* golden,
	const Comparison& comparison
) {
	const std::filesystem::path dir = AdapterOut();
	if (golden != nullptr) {
		WritePng(dir / std::format("{}.golden.png", name), *golden);
	}
	if (!comparison.diff.rgba.empty()) {
		WritePng(dir / std::format("{}.diff.png", name), comparison.diff);
	}

	const std::filesystem::path summary = GetOptions().out / "summary.md";
	const bool fresh = !std::filesystem::exists(summary);
	std::ofstream file(summary, std::ios::app);
	if (fresh) {
		file << std::format(
			"| Golden | Adapter | Result | Max channel difference | Pixels over {} | Files |\n"
			"|---|---|---|---|---|---|\n",
			kTolerance.channel
		);
	}
	const std::string adapter(AdapterName(GetOptions().adapter));
	std::string result = "differs";
	if (golden == nullptr) {
		result = "no golden";
	}
	else if (!comparison.same_size) {
		result = std::format("size {}x{}, golden {}x{}", actual.width, actual.height, golden->width, golden->height);
	}
	file << std::format(
		"| {} | {} | {} | {} | {:.3f}% (limit {:.3f}%) | `{}/{}.{}.png` |\n",
		name,
		adapter,
		result,
		comparison.max_channel,
		comparison.OverShare() * 100.0,
		kTolerance.share * 100.0,
		adapter,
		name,
		golden == nullptr ? "actual" : "{actual,golden,diff}"
	);
}

} // namespace render_images
