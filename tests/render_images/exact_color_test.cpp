// Colors that must reach the screen exactly as authored, whatever the exposure and the sample count: unlit surfaces, 3D
// lines and the clear color. The goldens allow a few levels of difference; these read the pixels back and allow none.
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "harness.hpp"

namespace render_images { namespace {

using engine::core::Rgba;
using engine::render::DrawShape;
using engine::render::RenderFrame;

constexpr int kSide = 128; // pixels, and world units across the view
constexpr Rgba kWhite{255, 255, 255, 255};

// Every value of every channel over i in 0..255, each channel in another order.
Rgba Swatch(const int i) {
	return {static_cast<uint8_t>(i), static_cast<uint8_t>(255 - i), static_cast<uint8_t>(i * 37 % 256), 255};
}

std::string Text(const Rgba c) { return std::format("{},{},{}", c.r, c.g, c.b); }

std::string PixelAt(const Image& image, const int x, const int y) {
	const uint8_t* at = &image.rgba[(static_cast<size_t>(y) * image.width + x) * 4];
	return Text({at[0], at[1], at[2], 255});
}

// A Frame seen straight on, one world unit a pixel: pixel (x, y), counted from the top left, is at world
// (x - 64, 64 - y).
RenderFrame FlatFrame() {
	RenderFrame frame;
	frame.post_process.bloom = 0.0F; // it spreads every color a little
	frame.settings.canvas = {kSide, kSide};
	constexpr float kHalf = kSide / 2.0F;
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(glm::vec3{0.0F, 0.0F, 50.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F}),
		.proj = glm::ortho(-kHalf, kHalf, -kHalf, kHalf, engine::render::kClipNear, engine::render::kClipFar),
		.projection = engine::render::Projection::Orthographic,
		.viewport = {0, 0, kSide, kSide},
	});
	return frame;
}

// Covers the pixels from (x, y), `size` wide and tall, with an unlit surface.
void Cover(RenderFrame& frame, const int x, const int y, const int size, engine::render::RenderMaterial material) {
	material.fields.unlit = true;
	const auto side = static_cast<float>(size);
	const glm::vec3 center{
		static_cast<float>(x) + side * 0.5F - kSide * 0.5F,
		kSide * 0.5F - static_cast<float>(y) - side * 0.5F,
		0.0F
	};
	frame.materials.push_back(material);
	frame.draws.push_back({
		.shape = DrawShape::Cube,
		.shape_size = {side, side, 1.0F},
		.material = static_cast<uint32_t>(frame.materials.size() - 1),
		.transform = glm::translate(glm::mat4{1.0F}, center),
		.bounds = {.center = center, .radius = side},
	});
}

TEST(ExactColors, UnlitLinesAndTheClearColorComeOutAsAuthored) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	RenderFrame frame = FlatFrame();
	const Rgba clear{37, 142, 251, 255};
	frame.settings.clear_color = clear;

	// The top half: 128 materials, 8 x 8 pixels each. Bottom left: a 16 x 16 texture, 4 pixels a texel.
	constexpr int kTile = 8;
	for (int i = 0; i < 128; ++i) {
		Cover(frame, i % 16 * kTile, i / 16 * kTile, kTile, {.fields = {.color = Swatch(i * 2 + 1)}});
	}
	engine::assets::ImageData image{.width = 16, .height = 16, .version = 1};
	for (int i = 0; i < 256; ++i) {
		const Rgba c = Swatch(i);
		image.rgba.insert(image.rgba.end(), {c.r, c.g, c.b, c.a});
	}
	constexpr flecs::entity_t kTexture = 500;
	frame.assets.push_back({.id = kTexture, .kind = engine::assets::AssetType::Texture, .version = 1, .data = &image});
	Cover(frame, 0, 64, 64, {.fields = {.color = {255, 255, 255, 255}}, .albedo = kTexture});

	// Bottom right: vertex colors on a 32 x 16 pixel mesh, then lines half a pixel apart, so the pixels inside the
	// band are covered whole, in two colors. The clear color shows below.
	const Rgba vertex{90, 200, 254, 255};
	const engine::assets::MeshData quad{
		.positions = {{0, -16, 0}, {32, -16, 0}, {32, 0, 0}, {0, 0, 0}},
		.indices = {0, 1, 2, 0, 2, 3},
		.colors = std::vector<glm::vec4>(4, glm::vec4(vertex.r, vertex.g, vertex.b, vertex.a) / 255.0F),
		.uvs = {},
		.version = 1,
	};
	constexpr flecs::entity_t kMesh = 501;
	frame.assets.push_back({.id = kMesh, .kind = engine::assets::AssetType::Mesh, .version = 1, .data = &quad});
	frame.materials.push_back({.fields = {.color = {255, 255, 255, 255}, .unlit = true}});
	frame.draws.push_back({
		.shape = DrawShape::Mesh,
		.mesh = kMesh,
		.material = static_cast<uint32_t>(frame.materials.size() - 1),
		.bounds = {.radius = 64.0F},
	});
	const std::array line_colors{Rgba{255, 230, 40, 255}, Rgba{3, 96, 180, 255}};
	for (int i = 0; i < 32; ++i) {
		const float y = -24.25F - static_cast<float>(i) * 0.5F; // rows 88 to 104
		frame.lines.push_back({.from = {2, y, 0}, .to = {62, y, 0}, .color = line_colors[i / 16]});
	}

	const int errors_before = ErrorCount();
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	for (const uint32_t samples : {4U, 1U}) {
		for (const float exposure : {0.0F, 2.5F, -3.0F, engine::render::kMaxExposure, -engine::render::kMaxExposure}) {
			SCOPED_TRACE(std::format("{} samples, exposure {}", samples, exposure));
			frame.settings.msaa_samples = samples;
			frame.post_process.exposure = exposure;
			const auto drawn =
				DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
			ASSERT_TRUE(drawn) << drawn.error();

			for (int i = 0; i < 128; ++i) {
				EXPECT_EQ(PixelAt(*drawn, i % 16 * kTile + 3, i / 16 * kTile + 3), Text(Swatch(i * 2 + 1)))
					<< "material";
			}
			for (int i = 0; i < 256; ++i) {
				const int row = 15 - i / 16; // a cube's front face shows the image bottom up
				EXPECT_EQ(PixelAt(*drawn, i % 16 * 4 + 1, 64 + row * 4 + 1), Text(Swatch(i))) << "texel " << i;
			}
			EXPECT_EQ(PixelAt(*drawn, 80, 72), Text(vertex)) << "vertex color";
			for (int x = 70; x < 120; x += 10) {
				EXPECT_EQ(PixelAt(*drawn, x, 91), Text(line_colors[0])) << "line";
				EXPECT_EQ(PixelAt(*drawn, x, 100), Text(line_colors[1])) << "line";
			}
			EXPECT_EQ(PixelAt(*drawn, 100, 120), Text(clear)) << "clear color";
		}
	}

	frame.views.clear(); // a menu
	const auto menu = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	ASSERT_TRUE(menu) << menu.error();
	EXPECT_EQ(PixelAt(*menu, 10, 10), Text(clear)) << "clear color of a Frame with no 3D view";
	EXPECT_EQ(ErrorCount(), errors_before) << "WebGPU errors while drawing (see the log)";
}

// Emissive light, 1.5 of it at -2 EV: 0.375 of white, which is 165 on the screen. Cut off at white it would be 137.
TEST(ExactColors, EmissiveLightGoesPastWhiteAndAddsToAnUnlitColor) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	RenderFrame frame = FlatFrame();
	frame.settings.clear_color = {0, 0, 0, 255};
	frame.post_process.exposure = -2.0F;
	frame.lights.push_back(
		{.kind = engine::render::LightKind::Directional, .id = 2, .direction = {0, 0, -1}, .intensity = 0}
	);
	Cover(
		frame,
		0,
		0,
		32,
		{.fields = {.color = {0, 0, 0, 255}, .emissive = {255, 255, 255, 255}, .emissive_strength = 1.5F}}
	);
	frame.materials.back().fields.unlit = false;
	Cover(
		frame,
		64,
		0,
		32,
		{.fields = {.color = {0, 90, 0, 255}, .emissive = {255, 0, 0, 255}, .emissive_strength = 1.5F}}
	);

	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto drawn = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	ASSERT_TRUE(drawn) << drawn.error();
	EXPECT_EQ(PixelAt(*drawn, 16, 16), "165,165,165") << "lit";
	EXPECT_EQ(PixelAt(*drawn, 80, 16), "165,90,0") << "unlit";
}

// A white wall 40 units from a light: within the inner angle a spot light gives exactly what a point light does, outside
// the outer one nothing, and in between some of it. An inner angle equal to the outer lights all up to a hard edge.
TEST(ExactColors, ASpotLightIsAPointLightWithinItsConeAndNothingOutsideIt) {
	using engine::render::LightKind;
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	RenderFrame frame = FlatFrame();
	frame.settings.clear_color = {0, 0, 0, 255};
	frame.environment.intensity = 0.0F;
	Cover(frame, 0, 0, kSide, {.fields = {.color = kWhite}});
	frame.materials.back().fields.unlit = false;
	frame.lights = {
		{.kind = LightKind::Directional, .id = 2, .direction = {0, 0, -1}, .intensity = 0},
		{.kind = LightKind::Point,
		 .id = 3,
		 .position = {0, 0, 40.5F},
		 .color = kWhite,
		 .intensity = 0.5F,
		 .range = 200.0F,
		 .attenuation = {1, 0, 0}},
	};
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto draw = [&] {
		return DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	};
	const auto point = draw();
	ASSERT_TRUE(point) << point.error();
	frame.lights[1].kind = LightKind::Spot;
	frame.lights[1].direction = {0, 0, -1};
	frame.lights[1].cone = {.inner = 20.0F, .outer = 30.0F}; // 14.6 and 23.1 pixels on the wall
	const auto soft = draw();
	ASSERT_TRUE(soft) << soft.error();
	frame.lights[1].cone.inner = 30.0F;
	const auto hard = draw();
	ASSERT_TRUE(hard) << hard.error();

	const std::string black = "0,0,0";
	EXPECT_NE(PixelAt(*point, 64, 64), black);
	EXPECT_NE(PixelAt(*point, 100, 64), black);
	for (const int x : {54, 64, 76}) {
		EXPECT_EQ(PixelAt(*soft, x, 64), PixelAt(*point, x, 64)) << x;
	}
	EXPECT_NE(PixelAt(*soft, 83, 64), PixelAt(*point, 83, 64)) << "between the angles";
	EXPECT_NE(PixelAt(*soft, 83, 64), black) << "between the angles";
	EXPECT_EQ(PixelAt(*soft, 90, 64), black);
	EXPECT_EQ(PixelAt(*hard, 85, 64), PixelAt(*point, 85, 64));
	EXPECT_EQ(PixelAt(*hard, 90, 64), black);
}

// Light of 0.503 from everywhere comes back whole from a white surface, metal or not, smooth or rough: 188 on the screen.
TEST(ExactColors, AWhiteSurfaceSendsBackAllOfAnEvenEnvironment) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	RenderFrame frame = FlatFrame();
	frame.environment = {.sky = kWhite, .horizon = kWhite, .ground = kWhite, .intensity = 0.503F};
	frame.lights.push_back(
		{.kind = engine::render::LightKind::Directional, .id = 2, .direction = {0, 0, -1}, .intensity = 0}
	);
	constexpr int kTile = 32;
	for (int i = 0; i < 8; ++i) {
		const float metallic = i < 4 ? 0.0F : 1.0F;
		const float roughness = static_cast<float>(i % 4) / 3.0F;
		Cover(
			frame,
			i % 4 * kTile,
			i / 4 * kTile,
			kTile,
			{.fields = {.color = kWhite, .metallic = metallic, .roughness = roughness}}
		);
		frame.materials.back().fields.unlit = false;
	}

	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto drawn = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	ASSERT_TRUE(drawn) << drawn.error();
	for (int i = 0; i < 8; ++i) {
		EXPECT_EQ(PixelAt(*drawn, i % 4 * kTile + 16, i / 4 * kTile + 16), "188,188,188") << "tile " << i;
	}
}

// 60 lights spread evenly over the half sphere in front of a rough white metal add up to an even environment's 0.503. All of
// it comes back: what bounces between the surface's bumps isn't lost.
TEST(ExactColors, ARoughWhiteMetalSendsBackAllOfItsDirectLight) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	RenderFrame frame = FlatFrame();
	frame.environment.intensity = 0.0F;
	frame.lights.push_back(
		{.kind = engine::render::LightKind::Directional, .id = 2, .direction = {0, 0, -1}, .intensity = 0}
	);
	constexpr int kLights = 60; // a cluster holds 64
	constexpr float kFar = 5000.0F;
	for (int i = 0; i < kLights; ++i) {
		const float z = (static_cast<float>(i) + 0.5F) / kLights;
		const float around = static_cast<float>(i) * 2.399963F; // the golden angle
		const float across = std::sqrt(1.0F - z * z);
		frame.lights.push_back({
			.kind = engine::render::LightKind::Point,
			.id = static_cast<flecs::entity_t>(10 + i),
			.position = glm::vec3{across * std::cos(around), across * std::sin(around), z} * kFar,
			.color = kWhite,
			.intensity = 2.0F * 0.503F / kLights,
			.range = kFar * 100.0F,
			.attenuation = {1.0F, 0.0F, 0.0F},
		});
	}
	constexpr int kTile = 64;
	const std::array<float, 2> roughnesses = {0.7F, 1.0F};
	for (int i = 0; i < 2; ++i) {
		const float roughness = roughnesses[static_cast<size_t>(i)];
		Cover(frame, i * kTile, 0, kTile, {.fields = {.color = kWhite, .metallic = 1.0F, .roughness = roughness}});
		frame.materials.back().fields.unlit = false;
	}

	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto drawn = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	ASSERT_TRUE(drawn) << drawn.error();
	for (int i = 0; i < 2; ++i) {
		const int red = drawn->rgba[(size_t{32} * drawn->width + static_cast<size_t>(i * kTile + 32)) * 4];
		EXPECT_NEAR(red, 188, 4) << "roughness " << roughnesses[static_cast<size_t>(i)];
	}
}

// A polished metal's normal map leans every other texel 30 degrees left or right. Shrunk until they blend, it is a rough
// surface facing the light, not a polished one with a blinding highlight.
TEST(ExactColors, BumpsTooSmallToSeeMakeASurfaceRougher) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	constexpr int kSize = 64;
	engine::assets::ImageData bumps{
		.width = kSize,
		.height = kSize,
		.version = 1,
		.sampler = {.filter = engine::assets::TextureFilter::Mipmapped},
	};
	for (int i = 0; i < kSize * kSize; ++i) {
		const auto lean = static_cast<uint8_t>((i % kSize + i / kSize) % 2 == 0 ? 191 : 64);
		bumps.rgba.insert(bumps.rgba.end(), {lean, 128, 238, 255});
	}
	constexpr flecs::entity_t kTexture = 500;
	RenderFrame frame = FlatFrame();
	frame.environment.intensity = 0.0F;
	frame.lights.push_back(
		{.kind = engine::render::LightKind::Directional,
		 .id = 2,
		 .direction = {0, 0, -1},
		 .color = kWhite,
		 .intensity = 0.2F}
	);
	frame.assets.push_back({.id = kTexture, .kind = engine::assets::AssetType::Texture, .version = 1, .data = &bumps});
	Cover(
		frame,
		56,
		56,
		kSize / 4,
		{.fields = {.color = kWhite, .metallic = 1.0F, .roughness = 0.1F}, .normal_map = kTexture}
	);
	frame.materials.back().fields.unlit = false;

	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto drawn = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	ASSERT_TRUE(drawn) << drawn.error();
	const int red = drawn->rgba[(size_t{64} * drawn->width + 64) * 4];
	EXPECT_LT(red, 180);
	EXPECT_GT(red, 60);
}

// A tile of a 1 x 1 `texel` image as the normal or the ORM map of `material`, lit from the front and all around.
std::string MappedTile(const Rgba texel, engine::render::RenderMaterial material, const bool orm) {
	const TestGpu* gpu = SharedGpu();
	if (gpu == nullptr) return {};
	const engine::assets::ImageData image{
		.width = 1,
		.height = 1,
		.version = 1,
		.rgba = {texel.r, texel.g, texel.b, texel.a},
	};
	constexpr flecs::entity_t kTexture = 500;
	(orm ? material.orm_map : material.normal_map) = kTexture;
	RenderFrame frame = FlatFrame();
	frame.environment = {.sky = kWhite, .horizon = kWhite, .ground = kWhite, .intensity = orm ? 0.503F : 0.0F};
	frame.lights.push_back({
		.kind = engine::render::LightKind::Directional,
		.id = 2,
		.direction = {0, 0, -1},
		.color = kWhite,
		.intensity = orm ? 0.0F : 0.5F,
	});
	frame.assets.push_back({.id = kTexture, .kind = engine::assets::AssetType::Texture, .version = 1, .data = &image});
	Cover(frame, 0, 0, kSide, material);
	frame.materials.back().fields.unlit = false;
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto drawn = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	EXPECT_TRUE(drawn) << drawn.error();
	return drawn ? PixelAt(*drawn, 64, 64) : std::string{};
}

TEST(ExactColors, NormalScaleLeansTheMapsNormalsMoreOrLess) {
	const auto drawn = [](const Rgba texel, const float scale) {
		return MappedTile(texel, {.fields = {.color = kWhite, .roughness = 1.0F, .normal_scale = scale}}, false);
	};
	constexpr Rgba kFlat{128, 128, 255, 255};
	constexpr Rgba kLeaning{204, 128, 230, 255}; // 0.6 to the side, 0.8 out
	EXPECT_NE(drawn(kLeaning, 1.0F), drawn(kFlat, 1.0F));
	EXPECT_EQ(drawn(kLeaning, 0.0F), drawn(kFlat, 1.0F));
	// Half of it is 0.3 to the side and 0.8 out: 0.351 and 0.936 at unit length.
	EXPECT_EQ(drawn(kLeaning, 0.5F), drawn({172, 128, 247, 255}, 1.0F));
}

// Light of 0.503 from everywhere, on a white surface the map says none of it reaches.
TEST(ExactColors, OcclusionStrengthSaysHowMuchOfTheMapsOcclusionCounts) {
	const auto drawn = [](const float strength) {
		return MappedTile(
			{0, 255, 255, 255},
			{.fields = {.color = kWhite, .roughness = 1.0F, .occlusion_strength = strength}},
			true
		);
	};
	EXPECT_EQ(drawn(1.0F), "0,0,0");
	EXPECT_EQ(drawn(0.5F), "137,137,137"); // half the light
	EXPECT_EQ(drawn(0.0F), "188,188,188");
}

// A mirror floor under a black sky, whose normal map tilts it: however it tilts, the white light from below the floor
// never shows in it.
TEST(ExactColors, ABentNormalNeverReflectsWhatIsBehindTheSurface) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	constexpr Rgba kBlack{0, 0, 0, 255};
	uint32_t version = 0;
	for (const Rgba bend : {Rgba{230, 128, 203, 255}, {25, 128, 203, 255}, {128, 230, 203, 255}, {128, 25, 203, 255}}) {
		SCOPED_TRACE(Text(bend));
		RenderFrame frame = FlatFrame();
		frame.views[0].view = glm::lookAt(glm::vec3{0.0F, 20.0F, 50.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F});
		frame.environment = {.sky = kBlack, .horizon = kBlack, .ground = kWhite, .intensity = 1.0F};
		frame.lights.push_back(
			{.kind = engine::render::LightKind::Directional, .id = 2, .direction = {0, -1, 0}, .intensity = 0}
		);
		const engine::assets::ImageData image{
			.width = 1,
			.height = 1,
			.version = ++version,
			.rgba = {bend.r, bend.g, bend.b, bend.a},
		};
		constexpr flecs::entity_t kTexture = 500;
		frame.assets.push_back(
			{.id = kTexture, .kind = engine::assets::AssetType::Texture, .version = version, .data = &image}
		);
		Cover(
			frame,
			32,
			32,
			64,
			{.fields = {.color = kWhite, .metallic = 1.0F, .roughness = 0.0F}, .normal_map = kTexture}
		);
		frame.materials.back().fields.unlit = false;
		frame.draws.back().shape_size = {64.0F, 1.0F, 64.0F};

		const auto drawn =
			DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
		ASSERT_TRUE(drawn) << drawn.error();
		// Not quite 0: the cube's texels at the horizon blend a little of the ground in.
		EXPECT_LE(drawn->rgba[(size_t{64} * drawn->width + 64) * 4], 16);
	}
}

// The same image Asset, drawn a quarter of its size: a material averages its light, the 2D list its stored values.
TEST(ExactColors, AShrunkImageIsAveragedInLinearLightByMaterialsAndAsStoredByTheCanvas) {
	const TestGpu* gpu = SharedGpu();
	ASSERT_NE(gpu, nullptr);
	constexpr int kSize = 64;
	engine::assets::ImageData checker{
		.width = kSize,
		.height = kSize,
		.version = 1,
		.sampler = {.filter = engine::assets::TextureFilter::Mipmapped},
	};
	for (int i = 0; i < kSize * kSize; ++i) {
		const auto value = static_cast<uint8_t>((i % kSize + i / kSize) % 2 * 255);
		checker.rgba.insert(checker.rgba.end(), {value, value, value, 255});
	}
	constexpr flecs::entity_t kTexture = 500;
	RenderFrame frame = FlatFrame();
	frame.assets.push_back(
		{.id = kTexture, .kind = engine::assets::AssetType::Texture, .version = 1, .data = &checker}
	);
	Cover(frame, 0, 0, kSize / 4, {.fields = {.color = {255, 255, 255, 255}}, .albedo = kTexture});
	engine::draw2d::DrawList list;
	list.PushTexturedRect(
		kTexture,
		{.x = 64, .y = 0, .w = kSize / 4.0F, .h = kSize / 4.0F},
		{.x = 0, .y = 0, .w = kSize, .h = kSize},
		{255, 255, 255, 255}
	);
	frame.canvas = list.commands;

	engine::gfx::Surface surface = engine::gfx::Surface::Offscreen(gpu->gpu, kSide, kSide);
	engine::render::WebGpuRenderer renderer(gpu->gpu, surface, GetOptions().assets);
	const auto drawn = DrawUntilComplete(gpu->gpu, surface, renderer, [&]() -> const RenderFrame& { return frame; });
	ASSERT_TRUE(drawn) << drawn.error();
	EXPECT_EQ(PixelAt(*drawn, 8, 8), "188,188,188");  // half of white's light, encoded
	EXPECT_EQ(PixelAt(*drawn, 72, 8), "128,128,128"); // half of white's stored value
}

}} // namespace render_images
