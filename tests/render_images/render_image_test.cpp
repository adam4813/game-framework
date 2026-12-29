// The image tests (render phase 2, #149 section 10): synthetic Frames drawn offscreen by the WebGPU Renderer on a
// software adapter and compared with the committed goldens, plus the comparison's and adapter check's own tests.
// README.md beside this file says how to run them and regenerate the goldens.
#include <array>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include "crash_visibility.hpp"
#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "golden_frames.hpp"
#include "harness.hpp"

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#endif

namespace render_images { namespace {

// --- The comparison --------------------------------------------------------------------------------------------------

Image Solid(const int width, const int height, const uint8_t value) {
	return {
		.width = width,
		.height = height,
		.rgba = std::vector<uint8_t>(static_cast<size_t>(width) * height * 4, value)
	};
}

TEST(ImageCompare, IdenticalImagesMatchWithNoDifference) {
	const Image image = Solid(4, 4, 100);

	const Comparison result = Compare(image, image, {.channel = 0, .share = 0.0});

	EXPECT_TRUE(result.Matches({.channel = 0, .share = 0.0}));
	EXPECT_EQ(result.max_channel, 0);
	EXPECT_EQ(result.over, 0);
}

TEST(ImageCompare, ADifferenceWithinTheChannelToleranceMatches) {
	const Image golden = Solid(4, 4, 100);
	Image actual = golden;
	actual.rgba[0] = 108; // 8 off, at the limit

	const Comparison result = Compare(actual, golden, {.channel = 8, .share = 0.0});

	EXPECT_TRUE(result.Matches({.channel = 8, .share = 0.0}));
	EXPECT_EQ(result.max_channel, 8);
}

TEST(ImageCompare, PixelsOverTheChannelToleranceFailOnceTheirShareIsTooLarge) {
	const Image golden = Solid(10, 10, 100); // 100 pixels
	Image actual = golden;
	actual.rgba[0] = 200;   // pixel 0, red
	actual.rgba[4 + 3] = 0; // pixel 1, alpha

	const Comparison result = Compare(actual, golden, {.channel = 8, .share = 0.0});

	EXPECT_EQ(result.over, 2);
	EXPECT_DOUBLE_EQ(result.OverShare(), 0.02);
	EXPECT_FALSE(result.Matches({.channel = 8, .share = 0.01}));
	EXPECT_TRUE(result.Matches({.channel = 8, .share = 0.02}));
}

TEST(ImageCompare, TheDiffMarksPixelsOverTheToleranceRedAndOthersThatDifferYellow) {
	const Image golden = Solid(3, 1, 100);
	Image actual = golden;
	actual.rgba[0] = 200; // pixel 0: over
	actual.rgba[4] = 103; // pixel 1: within

	const Comparison result = Compare(actual, golden, {.channel = 8, .share = 1.0});

	const auto pixel = [&](const size_t i) {
		return std::vector<uint8_t>(result.diff.rgba.begin() + i * 4, result.diff.rgba.begin() + i * 4 + 4);
	};
	EXPECT_EQ(pixel(0), (std::vector<uint8_t>{255, 0, 0, 255}));
	EXPECT_EQ(pixel(1), (std::vector<uint8_t>{255, 255, 0, 255}));
	EXPECT_EQ(pixel(2)[0], pixel(2)[1]); // gray
}

TEST(ImageCompare, ImagesOfDifferentSizesNeverMatch) {
	const Comparison result = Compare(Solid(4, 4, 0), Solid(4, 5, 0), {.channel = 255, .share = 1.0});

	EXPECT_FALSE(result.Matches({.channel = 255, .share = 1.0}));
}

TEST(ImageCompare, LitShareCountsPixelsBrighterThanTheThreshold) {
	Image image = Solid(2, 2, 0);
	image.rgba[2] = 50; // pixel 0's blue

	EXPECT_DOUBLE_EQ(LitShare(image, 8), 0.25);
	EXPECT_DOUBLE_EQ(LitShare(image, 50), 0.0);
}

// --- The adapter check -----------------------------------------------------------------------------------------------

TEST(AdapterCheck, SoftwareAdaptersAreKnownByVendorAndDeviceId) {
	EXPECT_TRUE(IsAdapter(AdapterKind::Warp, {.vendor_id = 0x1414, .device_id = 0x008C}));
	EXPECT_FALSE(IsAdapter(AdapterKind::Warp, {.vendor_id = 0x10DE, .device_id = 0x2684})); // a hardware GPU
	EXPECT_TRUE(IsAdapter(AdapterKind::Lavapipe, {.vendor_id = 0x10005, .device_id = 0}));
	EXPECT_FALSE(IsAdapter(AdapterKind::Lavapipe, {.vendor_id = 0x1002, .device_id = 0}));
	EXPECT_TRUE(IsAdapter(AdapterKind::SwiftShader, {.vendor_id = 0x1AE0, .device_id = 0xC0DE}));
}

TEST(AdapterCheck, OnTheWebSwiftShaderIsKnownByTheBrowsersStrings) {
	EXPECT_TRUE(IsAdapter(AdapterKind::SwiftShader, {.vendor = "google", .architecture = "swiftshader"}));
	EXPECT_FALSE(IsAdapter(AdapterKind::SwiftShader, {.vendor = "nvidia", .architecture = "lovelace"}));
}

TEST(AdapterCheck, TheGpuAdapterTakesWhateverIsThere) {
	EXPECT_TRUE(IsAdapter(AdapterKind::Gpu, {.vendor_id = 0x10DE, .device_id = 0x2684}));
}

TEST(AdapterCheck, AdaptersParseByTheirReportedNames) {
	for (const AdapterKind kind :
		 {AdapterKind::Warp, AdapterKind::Lavapipe, AdapterKind::SwiftShader, AdapterKind::Gpu}) {
		EXPECT_EQ(ParseAdapter(AdapterName(kind)), kind);
	}
	EXPECT_EQ(ParseAdapter("d3d12"), std::nullopt);
}

// --- The skinning pass's cost ----------------------------------------------------------------------------------------

// A paused or stopped animation costs nothing: the skinning pass poses a model only when its pose version moves.
TEST(SkinningPass, AModelWhosePoseHoldsStillIsNotPosedAgain) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	const auto golden_frame = MakeGoldenFrame("skinned_bend");
	ASSERT_NE(golden_frame, nullptr);
	engine::render::RenderFrame& frame = golden_frame->frame;
	ASSERT_EQ(frame.skins.size(), 1U);
	const int errors_before = ErrorCount();
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, golden_frame->width, golden_frame->height);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto first =
		DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const engine::render::RenderFrame& { return frame; });
	ASSERT_TRUE(first) << first.error();

	renderer.Render(frame);
	EXPECT_EQ(renderer.Stats().skins_posed, 0); // held still: no compute pass at all

	++frame.skins[0].pose_version;
	renderer.Render(frame);
	EXPECT_EQ(renderer.Stats().skins_posed, 1);
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
}

// --- The environment filter's cost -----------------------------------------------------------------------------------

TEST(EnvironmentFilter, RunsOnceForEachVersionAndNeverForAnIntensity) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	const auto golden_frame = MakeGoldenFrame("environment_reflections");
	ASSERT_NE(golden_frame, nullptr);
	engine::render::RenderFrame& frame = golden_frame->frame;
	frame.environment.version = 0; // what a world that sets no Environment draws with
	const int errors_before = ErrorCount();
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, golden_frame->width, golden_frame->height);
	int filtered = 0;
	const auto draw = [&](engine::render::WebGpuRenderer& renderer) {
		filtered = 0;
		auto image = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const engine::render::RenderFrame& {
			filtered += renderer.Stats().environment_filtered ? 1 : 0; // the Frame before
			return frame;
		});
		filtered += renderer.Stats().environment_filtered ? 1 : 0;
		return image;
	};
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto first = draw(renderer);
	ASSERT_TRUE(first) << first.error();
	EXPECT_EQ(filtered, 1);
	renderer.Render(frame);
	EXPECT_FALSE(renderer.Stats().environment_filtered);

	frame.environment.intensity = 0.2F;
	renderer.Render(frame);
	EXPECT_FALSE(renderer.Stats().environment_filtered);

	frame.environment.sky = {.r = 0, .g = 255, .b = 0, .a = 255};
	++frame.environment.version;
	renderer.Render(frame);
	EXPECT_TRUE(renderer.Stats().environment_filtered);
	renderer.Render(frame);
	EXPECT_FALSE(renderer.Stats().environment_filtered);

	// After a device loss a new Renderer draws the same world, whose version didn't move.
	const auto changed = draw(renderer);
	ASSERT_TRUE(changed) << changed.error();
	engine::render::WebGpuRenderer replacement(gpu->gpu, surface, GetOptions().assets);
	const auto recovered = draw(replacement);
	ASSERT_TRUE(recovered) << recovered.error();
	EXPECT_EQ(filtered, 1);
	EXPECT_EQ(Compare(*recovered, *changed, {.channel = 0, .share = 0.0}).over, 0);
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
}

// --- Instancing ------------------------------------------------------------------------------------------------------

// A horde whose entities each carry a Material of their own costs one draw call, and each keeps its own color.
TEST(Instancing, CubesOfDifferentColorsShareOneDrawCall) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	constexpr int kSide = 120;
	const std::vector<engine::core::Rgba> colors{{255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}};
	engine::render::RenderFrame frame;
	frame.post_process.bloom = 0.0F;
	frame.settings.canvas = {kSide, kSide};
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(glm::vec3{0.0F, 0.0F, 5.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F}),
		.proj = glm::perspective(glm::radians(60.0F), 1.0F, engine::render::kClipNear, engine::render::kClipFar),
		.viewport = {0, 0, kSide, kSide},
	});
	for (uint32_t i = 0; i < colors.size(); ++i) {
		const glm::vec3 center{(static_cast<float>(i) - 1.0F) * 1.5F, 0.0F, 0.0F}; // left to right
		frame.materials.push_back({.fields = {.color = colors[i], .unlit = true}});
		frame.draws.push_back({
			.shape = engine::render::DrawShape::Cube,
			.shape_size = glm::vec3{1.0F},
			.material = i,
			.transform = glm::translate(glm::mat4{1.0F}, center),
			.bounds = {.center = center, .radius = 1.0F},
		});
	}
	const int errors_before = ErrorCount();
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto image =
		DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const engine::render::RenderFrame& { return frame; });
	ASSERT_TRUE(image) << image.error();

	EXPECT_EQ(renderer.Stats().instances, 3);
	EXPECT_EQ(renderer.Stats().draw_calls, 1);
	const auto pixel = [&](const int x) {
		const auto at = image->rgba.begin() + (kSide / 2 * kSide + x) * 4;
		return std::vector<uint8_t>(at, at + 3);
	};
	EXPECT_EQ(pixel(25), (std::vector<uint8_t>{255, 0, 0}));
	EXPECT_EQ(pixel(60), (std::vector<uint8_t>{0, 255, 0}));
	EXPECT_EQ(pixel(95), (std::vector<uint8_t>{0, 0, 255}));
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
}

// --- Sun shadows -----------------------------------------------------------------------------------------------------

TEST(SunShadows, OnlyASunThatCastsDrawsAShadowMapAndItsCastersShareADraw) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	constexpr int kSide = 64;
	engine::render::RenderFrame frame;
	frame.post_process.bloom = 0.0F;
	frame.settings.canvas = {kSide, kSide};
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(glm::vec3{0.0F, 0.0F, 5.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F}),
		.proj = glm::perspective(glm::radians(60.0F), 1.0F, engine::render::kClipNear, engine::render::kClipFar),
		.viewport = {0, 0, kSide, kSide},
	});
	frame.lights = {
		{.kind = engine::render::LightKind::Directional, .id = 2, .direction = {0, -1, 0}, .casts_shadows = true}
	};
	// Two materials the scene can't draw together (one is unlit), both casting.
	frame.materials = {{}, {.fields = {.unlit = true}}};
	for (uint32_t i = 0; i < 2; ++i) {
		const glm::vec3 center{static_cast<float>(i) * 1.5F, 0.0F, 0.0F};
		frame.draws.push_back({
			.shape = engine::render::DrawShape::Cube,
			.shape_size = glm::vec3{1.0F},
			.material = i,
			.transform = glm::translate(glm::mat4{1.0F}, center),
			.bounds = {.center = center, .radius = 1.0F},
			.flags = engine::render::draw_flags::kCastsShadow,
		});
	}
	const int errors_before = ErrorCount();
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto draw = [&] {
		renderer.Render(frame);
		return std::pair{renderer.Stats().shadow_views, renderer.Stats().draw_calls};
	};

	frame.settings.shadow_cascades = 1;
	EXPECT_EQ(draw(), (std::pair{1, 3}));

	frame.lights[0].casts_shadows = false;
	EXPECT_EQ(draw(), (std::pair{0, 2}));

	frame.lights.clear();
	EXPECT_EQ(draw(), (std::pair{0, 2}));
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
}

// Cubes hanging out of view over a long floor, 3 m to 60 m away: each one's shadow is below it, whichever cascade
// holds it, and the floor beside it is lit.
TEST(SunShadows, EveryCascadeCountShadowsNearAndFar) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	constexpr int kSide = 256;
	const glm::vec3 eye{0.0F, 3.0F, 0.0F};
	const glm::mat4 view = glm::lookAt(eye, glm::vec3{0.0F, 2.0F, -10.0F}, glm::vec3{0.0F, 1.0F, 0.0F});
	const glm::mat4 proj =
		glm::perspective(glm::radians(80.0F), 1.0F, engine::render::kClipNear, engine::render::kClipFar);
	engine::render::RenderFrame frame;
	frame.post_process.bloom = 0.0F;
	frame.settings.canvas = {kSide, kSide};
	frame.settings.shadow_map_size = 1024;
	frame.views.push_back({.id = 1, .view = view, .proj = proj, .viewport = {0, 0, kSide, kSide}});
	frame.lights = {{
		.kind = engine::render::LightKind::Directional,
		.id = 2,
		.direction = {0, -1, 0},
		.color = {255, 255, 255, 255},
		.casts_shadows = true,
	}};
	frame.materials = {{.fields = {.color = {200, 200, 200, 255}}}};
	frame.draws.push_back({
		.shape = engine::render::DrawShape::Quad,
		.shape_size = {200.0F, 0.0F, 200.0F},
		.bounds = {.radius = 150.0F},
	});
	constexpr std::array kDepths{3.0F, 9.0F, 18.0F, 35.0F, 60.0F};
	for (const float depth : kDepths) {
		const float size = depth * 0.2F; // as wide on screen at any distance
		const glm::vec3 center{0.0F, 100.0F, -depth};
		frame.draws.push_back({
			.shape = engine::render::DrawShape::Cube,
			.shape_size = glm::vec3{size},
			.transform = glm::translate(glm::mat4{1.0F}, center),
			.bounds = {.center = center, .radius = size},
			.flags = engine::render::draw_flags::kCastsShadow,
		});
	}
	const int errors_before = ErrorCount();
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	for (uint32_t cascades = 1; cascades <= 4; ++cascades) {
		SCOPED_TRACE(cascades);
		frame.settings.shadow_cascades = cascades;
		const auto image = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const engine::render::RenderFrame& {
			return frame;
		});
		ASSERT_TRUE(image) << image.error();
		EXPECT_EQ(renderer.Stats().shadow_views, static_cast<int>(cascades));
		const auto red_light_at = [&](const glm::vec3 position) {
			const glm::vec4 clip = proj * view * glm::vec4(position, 1.0F);
			const int x = static_cast<int>((clip.x / clip.w * 0.5F + 0.5F) * kSide);
			const int y = static_cast<int>((0.5F - clip.y / clip.w * 0.5F) * kSide);
			const uint8_t red = image->rgba[(static_cast<size_t>(y) * kSide + x) * 4];
			return engine::core::SrgbToLinear(static_cast<float>(red) / 255.0F);
		};
		for (const float depth : kDepths) {
			const float shadowed = red_light_at({0.0F, 0.0F, -depth});
			const float lit = red_light_at({depth * 0.25F, 0.0F, -depth});
			EXPECT_LT(shadowed * 2.0F, lit) << depth << " m away";
		}
	}
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
}

// --- The goldens -----------------------------------------------------------------------------------------------------

class Golden : public testing::TestWithParam<std::string_view> {};

TEST_P(Golden, MatchesItsGolden) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	const std::string name(GetParam());
	const auto golden_frame = MakeGoldenFrame(name);
	ASSERT_NE(golden_frame, nullptr);
	const int errors_before = ErrorCount();

	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, golden_frame->width, golden_frame->height);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto actual = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const engine::render::RenderFrame& {
		return golden_frame->frame;
	});
	ASSERT_TRUE(actual) << actual.error();
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
	KeepActual(name, *actual);

	const std::filesystem::path golden_path = GoldenPath(name, golden_frame->per_adapter);
	if (GetOptions().update_goldens) {
		if (!golden_frame->per_adapter && GetOptions().adapter != kReferenceAdapter) {
			GTEST_SKIP() << name << "'s golden is shared and comes from " << AdapterName(kReferenceAdapter);
		}
		ASSERT_TRUE(WritePng(golden_path, *actual)) << "can't write " << golden_path.string();
		std::printf("[goldens] wrote %s\n", golden_path.string().c_str());
		return;
	}
	const auto golden = ReadPng(golden_path);
	if (!golden) {
		ReportMismatch(name, *actual, nullptr, {});
		FAIL() << "no golden at " << golden_path.string() << "; make it with --update-goldens";
	}
	const Comparison comparison = Compare(*actual, *golden, kTolerance);
	if (!comparison.Matches(kTolerance)) {
		ReportMismatch(name, *actual, &*golden, comparison);
		FAIL() << std::format(
			"{} differs from its golden on {}: {:.3f}% of pixels over {} (limit {:.3f}%), max channel difference {}; "
			"actual, golden and diff are in {}",
			name,
			AdapterName(GetOptions().adapter),
			comparison.OverShare() * 100.0,
			kTolerance.channel,
			kTolerance.share * 100.0,
			comparison.max_channel,
			GetOptions().out.string()
		);
	}
}

INSTANTIATE_TEST_SUITE_P(
	Frames,
	Golden,
	testing::ValuesIn(GoldenNames()),
	[](const testing::TestParamInfo<std::string_view>& info) { return std::string(info.param); }
);

}} // namespace render_images

#if defined(__EMSCRIPTEN__)
EM_JS_DEPS(render_image_test, "$stringToNewUTF8");

// Tells the page's driver (tools/render_image_web.mjs) the tests finished, and how.
EM_JS(void, ReportExit, (int code), { console.log("RENDER_TESTS_EXIT=" + code); });

// The page's query, decoded: the web build's command line, its arguments separated by '&'.
EM_JS(char*, PageQuery, (), { return stringToNewUTF8(decodeURIComponent(location.search.slice(1))); });

// The arguments the page's query carries, after the program name.
std::vector<std::string> QueryArguments() {
	char* query = PageQuery();
	std::vector<std::string> arguments{"render_image_test"};
	std::string_view rest = query;
	while (!rest.empty()) {
		const size_t end = rest.find('&');
		arguments.emplace_back(rest.substr(0, end));
		rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
	}
	free(query);
	return arguments;
}
#endif

int main(int argc, char** argv) {
	test_support::InstallCrashVisibility();
#if defined(__EMSCRIPTEN__)
	std::vector<std::string> query = QueryArguments();
	std::vector<char*> query_argv;
	for (std::string& argument : query) {
		query_argv.push_back(argument.data());
	}
	argc = static_cast<int>(query_argv.size());
	argv = query_argv.data();
#endif
	testing::InitGoogleTest(&argc, argv);
#if defined(__EMSCRIPTEN__)
	const std::filesystem::path exe_dir = "/";
#else
	const std::filesystem::path exe_dir = std::filesystem::absolute(argv[0]).parent_path();
#endif
	auto options = render_images::ParseOptions(argc, argv, exe_dir);
	if (!options) {
		std::fprintf(stderr, "%s\n", options.error().c_str());
		return 2;
	}
	render_images::SetOptions(*std::move(options));
	const int code = RUN_ALL_TESTS();
#if defined(__EMSCRIPTEN__)
	ReportExit(code);
#else
	render_images::ReleaseSharedGpu();
#endif
	return code;
}
