// Bloom: what it costs when it's off, that it only spreads light and never adds any, that one very bright texel stays
// tame, and that the glow covers the same share of the screen at any size.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <limits>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <gtest/gtest.h>

#include "engine/core/srgb.hpp"
#include "engine/render/webgpu/bloom.hpp"
#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "harness.hpp"
#include "readback.hpp"

namespace render_images { namespace {

using engine::render::RenderFrame;

constexpr uint8_t kBackground = 60;

// A gray Frame of `width` x `height`, seen straight on: the view is 2 units tall, centered on the origin.
RenderFrame FlatFrame(const int width, const int height, const float bloom) {
	RenderFrame frame;
	frame.settings.canvas = {width, height};
	frame.settings.clear_color = {kBackground, kBackground, kBackground, 255};
	frame.settings.msaa_samples = 1;
	frame.post_process.bloom = bloom;
	const float aspect = static_cast<float>(width) / static_cast<float>(height);
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(glm::vec3{0.0F, 0.0F, 50.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F}),
		.proj = glm::ortho(-aspect, aspect, -1.0F, 1.0F, engine::render::kClipNear, engine::render::kClipFar),
		.projection = engine::render::Projection::Orthographic,
		.viewport = {0, 0, width, height},
	});
	return frame;
}

// A square giving off `light`, `side` view units wide.
void AddLamp(RenderFrame& frame, const glm::vec2 center, const float side, const float light) {
	frame.materials.push_back({
		.fields = {
			.color = {0, 0, 0, 255},
			.unlit = true,
			.emissive = {255, 255, 255, 255},
			.emissive_strength = light,
		},
	});
	frame.draws.push_back({
		.shape = engine::render::DrawShape::Cube,
		.shape_size = {side, side, 1.0F},
		.material = static_cast<uint32_t>(frame.materials.size() - 1),
		.transform = glm::translate(glm::mat4{1.0F}, glm::vec3{center, 0.0F}),
		.bounds = {.center = {center, 0.0F}, .radius = side + 1.0F},
	});
}

// Draws Frames of any size, on one Renderer.
class Screen {
public:
	Screen() : surface_(engine::gfx::Surface::Offscreen(SharedGpu()->gpu, 16, 16)) {}

	Image Draw(const RenderFrame& frame) {
		const int errors_before = ErrorCount();
		const auto [width, height] = frame.settings.canvas;
		surface_.Configure(static_cast<uint32_t>(width), static_cast<uint32_t>(height), true);
		auto drawn =
			DrawUntilComplete(SharedGpu()->gpu, surface_, renderer_, [&]() -> const RenderFrame& { return frame; });
		EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
		EXPECT_TRUE(drawn) << (drawn ? "" : drawn.error());
		return drawn ? *drawn : Image{};
	}
	[[nodiscard]] const engine::render::RenderStats& Stats() const { return renderer_.Stats(); }

private:
	engine::gfx::Surface surface_;
	engine::render::WebGpuRenderer renderer_{SharedGpu()->gpu, surface_, GetOptions().assets};
};

int Red(const Image& image, const int x, const int y) {
	return image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
}

TEST(Bloom, IsTimedAsOnePassAndNotAtAllAtZero) {
	ASSERT_NE(SharedGpu(), nullptr);
	Screen screen;
	// How many rows named bloom the newest Frame timed has.
	const auto rows = [&](const float bloom) -> int64_t {
		RenderFrame frame = FlatFrame(320, 180, bloom);
		AddLamp(frame, {0.0F, 0.0F}, 0.2F, 4.0F);
		int64_t count = -1;
		for (int i = 0; i < 20; ++i) { // a Frame's times come back up to 3 Frames later, or never
			screen.Draw(frame);
			const auto& passes = screen.Stats().gpu_passes;
			if (!passes.empty()) count = std::ranges::count(passes, "bloom", &engine::render::GpuPassTime::pass);
		}
		return count;
	};
	screen.Draw(FlatFrame(320, 180, 0.0F));
	if (screen.Stats().gpu_timing == engine::render::GpuTiming::NotSupported) {
		GTEST_SKIP() << "the adapter times no passes";
	}
	EXPECT_EQ(rows(0.04F), 1);
	EXPECT_EQ(rows(0.0F), 0);
}

// Even at 1, where the picture is nothing but bloom. The exposure scales both alike.
TEST(Bloom, LeavesAnEvenPictureAsItIs) {
	ASSERT_NE(SharedGpu(), nullptr);
	Screen screen;
	for (const float exposure : {0.0F, 3.0F, -3.0F}) {
		RenderFrame frame = FlatFrame(200, 90, 1.0F);
		frame.settings.msaa_samples = 4;
		frame.post_process.exposure = exposure;
		const Image image = screen.Draw(frame);
		ASSERT_FALSE(image.rgba.empty());
		int strayed = 0;
		for (int i = 0; i < image.width * image.height; ++i) {
			strayed += std::abs(Red(image, i % image.width, i / image.width) - kBackground) > 1 ? 1 : 0;
		}
		EXPECT_EQ(strayed, 0) << "exposure " << exposure;
	}
}

// The glow at some distances from a lamp, as shares of the height, at 1280 x 720 and at twice that size.
TEST(Bloom, CoversTheSameShareOfTheScreenAtTwiceTheSize) {
	ASSERT_NE(SharedGpu(), nullptr);
	Screen screen;
	constexpr std::array kDistances{0.02F, 0.05F, 0.1F, 0.15F, 0.2F};
	std::array<std::array<float, kDistances.size()>, 2> glow{};
	for (int i = 0; i < 2; ++i) {
		const int height = 720 << i;
		RenderFrame frame = FlatFrame(height * 16 / 9, height, 1.0F);
		frame.settings.clear_color = {0, 0, 0, 255};
		AddLamp(frame, {0.0F, 0.0F}, 0.4F, 1.0F);
		const Image image = screen.Draw(frame);
		ASSERT_FALSE(image.rgba.empty());
		for (size_t d = 0; d < kDistances.size(); ++d) {
			const int x = image.width / 2 + static_cast<int>((0.1F + kDistances[d]) * static_cast<float>(height));
			glow[i][d] = engine::core::SrgbToLinear(static_cast<float>(Red(image, x, height / 2)) / 255.0F);
		}
	}
	for (size_t d = 0; d < kDistances.size(); ++d) {
		EXPECT_GT(glow[0][d], 0.002F) << kDistances[d];
		EXPECT_NEAR(glow[1][d] / glow[0][d], 1.0F, 0.15F) << kDistances[d];
	}
}

// A highlight as bright as the target holds, creeping over the screen a pixel at a time.
TEST(Bloom, AVeryBrightHighlightNeitherFlickersNorMakesBlocks) {
	ASSERT_NE(SharedGpu(), nullptr);
	Screen screen;
	constexpr int kWidth = 320;
	constexpr int kHeight = 180;
	constexpr float kPixel = 2.0F / kHeight;
	for (const int size : {1, 2}) {
		std::array<int, 3> before{};
		for (int shift = 0; shift < 4; ++shift) {
			SCOPED_TRACE(std::format("{} pixels wide, moved by {}", size, shift));
			RenderFrame frame = FlatFrame(kWidth, kHeight, 0.04F);
			const float at = (static_cast<float>(shift) + static_cast<float>(size) * 0.5F) * kPixel;
			AddLamp(frame, {at, at}, static_cast<float>(size) * kPixel, 65000.0F);
			const Image image = screen.Draw(frame);
			ASSERT_FALSE(image.rgba.empty());
			const int row = kHeight / 2 - 1 - shift;
			const int edge = kWidth / 2 + shift + size;
			const std::array glow{Red(image, edge + 2, row), Red(image, edge + 8, row), Red(image, edge + 30, row)};
			if (size == 1) EXPECT_LE(glow[0], kBackground + 3) << "one texel barely glows";
			if (size == 2) EXPECT_GT(glow[1], kBackground + 30) << "a real highlight does";
			for (size_t i = 0; shift > 0 && i < glow.size(); ++i) {
				EXPECT_NEAR(glow[i], before[i], 3);
			}
			before = glow;
			for (int x = edge; x + 1 < kWidth; ++x) {
				ASSERT_LE(Red(image, x + 1, row), Red(image, x, row)) << "the glow only falls, at " << x;
				ASSERT_GE(Red(image, x, row), kBackground - 2) << "a NaN comes out black";
			}
		}
	}
}

// What a window dragged to another size and a level that sets 0 draw is what a new Renderer draws there.
TEST(Bloom, FollowsTheWindowsSizeAndTheLevelsSetting) {
	ASSERT_NE(SharedGpu(), nullptr);
	Screen dragged;
	struct Step {
		int width;
		int height;
		uint32_t samples;
		float bloom;
	};
	for (const auto& [width, height, samples, bloom] :
		 {Step{320, 180, 4, 0.2F},
		  {200, 300, 4, 0.2F},
		  {320, 180, 1, 0.2F},
		  {320, 180, 1, 0.0F},
		  {320, 180, 4, 0.2F},
		  {3, 200, 4, 0.2F},
		  {1, 1, 4, 0.2F},
		  {160, 90, 4, 0.2F}}) {
		SCOPED_TRACE(std::format("{} x {}, {} samples, bloom {}", width, height, samples, bloom));
		RenderFrame frame = FlatFrame(width, height, bloom);
		frame.settings.msaa_samples = samples;
		AddLamp(frame, {0.3F, 0.2F}, 0.5F, 5.0F);
		Screen fresh;
		EXPECT_EQ(dragged.Draw(frame), fresh.Draw(frame));
	}
}

// A NaN, an infinity and negative light in the color target: only the pixels around them may tell.
TEST(Bloom, ANanOrAnInfinityDoesNotSpread) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	const wgpu::Device& device = gpu->gpu.device;
	constexpr uint32_t kSide = 256;
	constexpr float kLight = 0.5F;
	const int errors_before = ErrorCount();

	const wgpu::TextureDescriptor described{
		.usage = wgpu::TextureUsage::TextureBinding | wgpu::TextureUsage::CopyDst,
		.size = {.width = kSide, .height = kSide},
		.format = engine::gfx::kColorFormat,
	};
	const wgpu::Texture color = device.CreateTexture(&described);
	std::vector<uint64_t> texels(size_t{kSide} * kSide, glm::packHalf4x16(glm::vec4(kLight, kLight, kLight, 1.0F)));
	constexpr float kInfinity = std::numeric_limits<float>::infinity();
	const auto put = [&](const uint32_t x, const uint32_t y, const float value) {
		texels[size_t{y} * kSide + x] = glm::packHalf4x16(glm::vec4(value, value, value, 1.0F));
	};
	put(40, 40, std::numeric_limits<float>::quiet_NaN());
	put(200, 40, kInfinity);
	put(40, 200, -kInfinity);
	put(200, 200, -1000.0F);
	const wgpu::TexelCopyTextureInfo destination{.texture = color};
	const wgpu::TexelCopyBufferLayout rows{.bytesPerRow = kSide * sizeof(uint64_t), .rowsPerImage = kSide};
	gpu->gpu.queue.WriteTexture(&destination, texels.data(), texels.size() * sizeof(uint64_t), &rows, &described.size);

	engine::render::Bloom bloom(gpu->gpu, GetOptions().assets / engine::gfx::kEngineShaderDir);
	const wgpu::TextureView view = color.CreateView();
	engine::gfx::ShaderSource source;
	source.AppendText(
		R"(
@group(0) @binding(1) var glow: texture_2d<f32>;
@vertex fn vs_main(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
	return vec4f(f32((i << 1u) & 2u) * 2.0 - 1.0, f32(i & 2u) * 2.0 - 1.0, 0.0, 1.0);
}
@fragment fn fs_main(@builtin(position) at: vec4f) -> @location(0) vec4f {
	return vec4f(textureLoad(glow, vec2u(at.xy), 0).rgb, 1.0);
})",
		"show glow"
	);
	engine::gfx::ShaderBuild shader(gpu->gpu, source, "show glow");
	RenderFrame idle; // drawing it lets a browser compile
	Screen screen;
	for (int i = 0;
		 i < 500
		 && (!bloom.Prepare(view, kSide, kSide, 1) || shader.Poll(gpu->gpu.instance) != engine::gfx::BuildState::Ready);
		 ++i) {
		idle.settings.canvas = {16, 16};
		screen.Draw(idle);
	}
	ASSERT_TRUE(bloom.Prepare(view, kSide, kSide, 1));

	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide / 2, kSide / 2);
	const wgpu::PipelineLayoutDescriptor layout{.bindGroupLayoutCount = 1, .bindGroupLayouts = &bloom.GroupLayout()};
	const wgpu::ColorTargetState target{.format = surface.Format()};
	const wgpu::FragmentState fragment{
		.module = shader.Module(),
		.entryPoint = "fs_main",
		.targetCount = 1,
		.targets = &target,
	};
	wgpu::RenderPipelineDescriptor show;
	show.layout = device.CreatePipelineLayout(&layout);
	show.vertex.module = shader.Module();
	show.vertex.entryPoint = "vs_main";
	show.fragment = &fragment;

	const wgpu::Texture shown = surface.Acquire();
	engine::gfx::GpuTimer timer(gpu->gpu);
	const wgpu::CommandEncoder encoder = device.CreateCommandEncoder();
	bloom.Encode(encoder, timer, 1.0F);
	const wgpu::RenderPassColorAttachment attachment{
		.view = shown.CreateView(),
		.loadOp = wgpu::LoadOp::Clear,
		.storeOp = wgpu::StoreOp::Store,
	};
	const wgpu::RenderPassDescriptor pass_descriptor{.colorAttachmentCount = 1, .colorAttachments = &attachment};
	const wgpu::RenderPassEncoder pass = encoder.BeginRenderPass(&pass_descriptor);
	pass.SetPipeline(device.CreateRenderPipeline(&show));
	pass.SetBindGroup(0, bloom.Group());
	pass.Draw(3);
	pass.End();
	const wgpu::CommandBuffer commands = encoder.Finish();
	gpu->gpu.queue.Submit(1, &commands);
	const auto image = ReadTexture(gpu->gpu, shown);
	ASSERT_TRUE(image) << image.error();
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";

	int strayed = 0;
	for (int y = 0; y < image->height; ++y) {
		for (int x = 0; x < image->width; ++x) {
			strayed += std::abs(Red(*image, x, y) - static_cast<int>(kLight * 255.0F)) > 20 ? 1 : 0;
		}
	}
	EXPECT_LE(strayed, 4 * 16) << "at most a few texels around each";
}

}} // namespace render_images
