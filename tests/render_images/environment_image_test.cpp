// An .hdr image as the Environment: how the sky lies around the scene, a sun as bright as the target holds, and what
// happens to an image that can't be one or is used as something else.

#include <algorithm>
#include <array>
#include <format>
#include <string>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/trigonometric.hpp>
#include <gtest/gtest.h>

#include "engine/core/srgb.hpp"
#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "harness.hpp"

namespace render_images { namespace {

using engine::assets::ImageData;
using engine::core::Rgba;
using engine::render::RenderFrame;

constexpr int kSide = 64; // pixels
constexpr flecs::entity_t kImage = 500;

// An empty Frame seen from the origin along `forward`.
RenderFrame FrameTowards(const glm::vec3 forward, const engine::render::Projection projection) {
	RenderFrame frame;
	frame.post_process.bloom = 0.0F; // these read pixels back
	frame.settings.canvas = {kSide, kSide};
	frame.settings.clear_color = {10, 20, 30, 255};
	const bool parallel = projection == engine::render::Projection::Orthographic;
	const auto near_plane = engine::render::kClipNear;
	const auto far_plane = engine::render::kClipFar;
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(glm::vec3{0.0F}, forward, {0.0F, 1.0F, 0.0F}),
		.proj = parallel ? glm::ortho(-1.0F, 1.0F, -1.0F, 1.0F, near_plane, far_plane)
						 : glm::perspective(glm::radians(45.0F), 1.0F, near_plane, far_plane),
		.projection = projection,
		.viewport = {0, 0, kSide, kSide},
	});
	return frame;
}

void UseImage(RenderFrame& frame, const ImageData& image) {
	frame.assets.push_back({.id = kImage, .kind = engine::assets::AssetType::Texture, .data = &image});
	frame.environment.image = kImage;
	frame.environment.intensity = 1.0F;
	++frame.environment.version;
}

// A white sphere of `roughness` straight ahead, filling most of the view.
void AddSphere(RenderFrame& frame, const float roughness) {
	const glm::vec3 center{0.0F, 0.0F, -3.0F};
	// Or the default sun shines.
	frame.lights.push_back(
		{.kind = engine::render::LightKind::Directional, .direction = {0.0F, -1.0F, 0.0F}, .intensity = 0.0F}
	);
	frame.materials.push_back({.fields = {.color = {255, 255, 255, 255}, .metallic = 1.0F, .roughness = roughness}});
	frame.draws.push_back({
		.shape = engine::render::DrawShape::Sphere,
		.shape_size = glm::vec3{1.0F},
		.transform = glm::translate(glm::mat4{1.0F}, center),
		.bounds = {.center = center, .radius = 1.0F},
	});
}

std::array<int, 3> PixelAt(const Image& image, const int x, const int y) {
	const uint8_t* at = &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
	return {at[0], at[1], at[2]};
}

// `frame` drawn by a new Renderer, with no GPU error.
Image Drawn(const RenderFrame& frame) {
	const TestGpu* gpu = SharedGpu();
	if (gpu == nullptr) return {};
	const int errors_before = ErrorCount();
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	auto drawn = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	EXPECT_EQ(ErrorCount(), errors_before);
	EXPECT_TRUE(drawn) << (drawn ? "" : drawn.error());
	return drawn ? *drawn : Image{};
}

TEST(EnvironmentImage, TheSkyLiesAroundTheSceneAndTurnsWithIt) {
	// Four colors, a quarter of the way around each: ahead, right, behind and left.
	const std::array<glm::vec3, 4> colors{
		{{0.5F, 0.1F, 0.1F}, {0.1F, 0.5F, 0.1F}, {0.1F, 0.1F, 0.5F}, {0.4F, 0.4F, 0.1F}}
	};
	ImageData image{.width = 16, .height = 8};
	for (int i = 0; i < image.width * image.height; ++i) {
		image.light.push_back(colors[static_cast<size_t>((i % 16 + 16 + 2 - 8) % 16 / 4)]);
	}
	const std::array<glm::vec3, 4> ways{{{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}}};
	for (int quarter_turns = 0; quarter_turns < 2; ++quarter_turns) {
		for (size_t way = 0; way < ways.size(); ++way) {
			SCOPED_TRACE(std::format("way {}, {} quarter turns", way, quarter_turns));
			RenderFrame frame = FrameTowards(ways[way], engine::render::Projection::Orthographic);
			UseImage(frame, image);
			frame.environment.draw_background = true;
			frame.environment.rotation = glm::radians(90.0F) * static_cast<float>(quarter_turns);
			const Image drawn = Drawn(frame);
			ASSERT_FALSE(drawn.rgba.empty());
			// A quarter turn carries what was ahead to the left, as a Transform's rotation around y would.
			const glm::vec3 expected = colors[(way + static_cast<size_t>(quarter_turns)) % 4];
			// An orthographic view looks one way everywhere, so its corners show what its middle does.
			for (const auto& [x, y] : {std::pair{32, 32}, {1, 1}, {62, 62}}) {
				const std::array<int, 3> shown = PixelAt(drawn, x, y);
				for (int c = 0; c < 3; ++c) {
					EXPECT_NEAR(shown[static_cast<size_t>(c)], engine::core::LinearToSrgb(expected[c]) * 255.0F, 1.5F);
				}
			}
		}
	}
}

TEST(EnvironmentImage, AHalfTransparentLineBlendsWithTheSkyBehindIt) {
	const ImageData image{.width = 1, .height = 1, .light = {glm::vec3{0.5F, 0.1F, 0.1F}}};
	RenderFrame frame = FrameTowards({0.0F, 0.0F, -1.0F}, engine::render::Projection::Orthographic);
	UseImage(frame, image);
	frame.environment.draw_background = true;
	const Rgba green{0, 128, 0, 128}; // dim, so the tone curve leaves the sum alone
	for (int i = 0; i < 32; ++i) {    // half a pixel apart, so the rows inside the band are covered whole
		const float y = (static_cast<float>(i) - 16.0F) * 0.5F / (kSide / 2.0F);
		frame.lines.push_back({.from = {-0.9F, y, -1.0F}, .to = {0.9F, y, -1.0F}, .color = green});
	}
	const Image drawn = Drawn(frame);
	ASSERT_FALSE(drawn.rgba.empty());
	const float red = 0.5F * (1.0F - 128.0F / 255.0F);
	EXPECT_NEAR(PixelAt(drawn, 32, 32)[0], engine::core::LinearToSrgb(red) * 255.0F, 1.5F);
}

TEST(EnvironmentImage, ASunAsBrightAsTheTargetHoldsLeavesNoSpecklesOrBlackPixels) {
	ImageData dim{.width = 512, .height = 256};
	dim.light.assign(static_cast<size_t>(dim.width) * dim.height, glm::vec3{0.05F});
	ImageData sunny = dim;
	sunny.light[static_cast<size_t>(80 * dim.width + 30)] =
		glm::vec3{engine::assets::kBrightestLight}; // behind the eye
	for (const float roughness : {0.0F, 0.3F, 0.6F, 1.0F}) {
		SCOPED_TRACE(roughness);
		RenderFrame frame = FrameTowards({0.0F, 0.0F, -1.0F}, engine::render::Projection::Perspective);
		AddSphere(frame, roughness);
		UseImage(frame, dim);
		const Image without = Drawn(frame);
		frame.assets.clear();
		UseImage(frame, sunny);
		const Image with = Drawn(frame);
		ASSERT_EQ(without.rgba.size(), with.rgba.size());
		ASSERT_FALSE(with.rgba.empty());
		int darker = 0;
		int speckles = 0;
		constexpr int kStep = 8;        // levels
		for (int y = 16; y < 48; ++y) { // well inside the sphere
			// One highlight: along a row the light rises, then falls, and never rises again.
			int brightest = 0;
			int lowest_after = 255;
			for (int x = 16; x < 48; ++x) {
				const int shown = PixelAt(with, x, y)[0];
				darker += shown < PixelAt(without, x, y)[0] - 1 ? 1 : 0;
				if (shown >= brightest) {
					brightest = shown;
					lowest_after = 255;
				}
				else if (shown <= brightest - kStep) {
					speckles += shown >= lowest_after + kStep ? 1 : 0;
					lowest_after = std::min(lowest_after, shown);
				}
			}
		}
		EXPECT_EQ(darker, 0); // a NaN or an infinity comes out black
		EXPECT_EQ(speckles, 0);
	}
}

TEST(EnvironmentImage, AnImageWithoutLightLeavesTheGradient) {
	const ImageData broken{};
	RenderFrame frame = FrameTowards({0.0F, 0.0F, -1.0F}, engine::render::Projection::Perspective);
	AddSphere(frame, 0.5F);
	frame.environment.intensity = 1.0F;
	const Image gradient = Drawn(frame);
	ASSERT_FALSE(gradient.rgba.empty());
	UseImage(frame, broken);
	EXPECT_EQ(Drawn(frame), gradient);
	frame.assets.clear(); // still loading: the Frame lists no such Asset
	EXPECT_EQ(Drawn(frame), gradient);
}

TEST(EnvironmentImage, AMaterialAndTheCanvasDrawAnHdrAsNoTexture) {
	const ImageData image{.width = 1, .height = 1, .light = {glm::vec3{0.5F}}};
	RenderFrame frame = FrameTowards({0.0F, 0.0F, -1.0F}, engine::render::Projection::Perspective);
	AddSphere(frame, 0.5F);
	frame.materials.front().fields.unlit = true;
	frame.assets.push_back({.id = kImage, .kind = engine::assets::AssetType::Texture, .data = &image});
	engine::draw2d::DrawList list;
	list.PushTexturedRect(kImage, {.x = 0, .y = 0, .w = 8, .h = 8}, {200, 100, 50, 255});
	frame.canvas = list.commands;
	frame.materials.front().albedo = kImage;
	frame.materials.front().normal_map = kImage;
	const Image drawn = Drawn(frame);
	ASSERT_FALSE(drawn.rgba.empty());
	EXPECT_EQ(PixelAt(drawn, 4, 4), (std::array{200, 100, 50}));
	EXPECT_EQ(PixelAt(drawn, 32, 32), (std::array{255, 255, 255}));
}

}} // namespace render_images
