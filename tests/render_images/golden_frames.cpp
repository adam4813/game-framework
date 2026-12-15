#include "golden_frames.hpp"

#include <array>
#include <cmath>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

namespace render_images {

namespace {

using namespace engine;
using render::DrawItem;
using render::DrawShape;
using render::RenderFrame;

constexpr uint32_t kWidth = 160;
constexpr uint32_t kHeight = 120;
constexpr float kFovDegrees = 45.0F;
constexpr uint8_t kOpaque = 255;
constexpr uint8_t kSeeThrough = 140; // the translucent cubes' alpha

core::Rgba Color(const uint8_t r, const uint8_t g, const uint8_t b, const uint8_t a = kOpaque) {
	return {.r = r, .g = g, .b = b, .a = a};
}

// Builds a GoldenFrame: a camera, a sun, then shapes, materials, textures and lines added one by one.
class Builder {
public:
	explicit Builder(const std::string_view name) : golden_(std::make_unique<GoldenFrame>()) {
		golden_->name = name;
		golden_->width = kWidth;
		golden_->height = kHeight;
	}

	void Camera(const glm::vec3 eye, const glm::vec3 target) {
		const float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
		Frame().views.push_back({
			.id = 1,
			.view = glm::lookAt(eye, target, {0.0F, 1.0F, 0.0F}),
			.proj = glm::perspective(glm::radians(kFovDegrees), aspect, render::kClipNear, render::kClipFar),
			.viewport = {0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight)},
		});
	}

	void Sun() {
		Frame().lights.push_back({
			.kind = render::LightKind::Directional,
			.id = 2,
			.direction = glm::normalize(glm::vec3{-0.5F, -1.0F, -0.35F}),
			.color = Color(255, 244, 214),
			.specular_strength = 0.4F,
			.shininess = 24.0F,
		});
	}

	void PointLight(const glm::vec3 position, const core::Rgba color, const float range) {
		const render::PointLight defaults{};
		Frame().lights.push_back({
			.kind = render::LightKind::Point,
			.id = 3 + Frame().lights.size(),
			.position = position,
			.color = color,
			.intensity = 1.5F,
			.range = range,
			.attenuation = {defaults.constant, defaults.linear, defaults.quadratic},
		});
	}

	// A square checker texture of `size` texels in cells of `cell` texels.
	flecs::entity_t Checker(const int size, const int cell, const assets::TextureFilter filter) {
		assets::ImageData& image = golden_->images.emplace_back();
		image.width = size;
		image.height = size;
		image.version = 1;
		image.sampler = {.filter = filter, .wrap = assets::TextureWrap::Repeat};
		image.rgba.resize(static_cast<size_t>(size) * size * 4);
		for (int y = 0; y < size; ++y) {
			for (int x = 0; x < size; ++x) {
				const bool dark = ((x / cell) + (y / cell)) % 2 == 1;
				const core::Rgba texel = dark ? Color(40, 60, 150) : Color(235, 225, 190);
				uint8_t* out = &image.rgba[(static_cast<size_t>(y) * size + x) * 4];
				out[0] = texel.r;
				out[1] = texel.g;
				out[2] = texel.b;
				out[3] = texel.a;
			}
		}
		const flecs::entity_t id = kFirstAsset + golden_->images.size();
		Frame().assets.push_back({.id = id, .kind = assets::AssetType::Texture, .version = 1, .data = &image});
		return id;
	}

	uint32_t Material(const core::Rgba color, const flecs::entity_t albedo = 0, const bool unlit = false) {
		Frame().materials.push_back({.fields = {.color = color, .unlit = unlit}, .albedo = albedo});
		return static_cast<uint32_t>(Frame().materials.size() - 1);
	}

	// A shape of `size` (DrawItem::shape_size) placed by `transform`, bounded by a sphere `radius` around its origin.
	void Shape(
		const DrawShape shape,
		const glm::vec3 size,
		const glm::mat4& transform,
		const uint32_t material,
		const float radius,
		const uint32_t flags = 0
	) {
		Frame().draws.push_back(
			DrawItem{
				.shape = shape,
				.shape_size = size,
				.material = material,
				.transform = transform,
				.bounds = {.center = glm::vec3(transform[3]), .radius = radius},
				.flags = flags,
				.entity = kFirstEntity + Frame().draws.size(),
			}
		);
	}

	void Floor(const glm::vec2 size, const uint32_t material, const glm::vec3 at = {0.0F, 0.0F, 0.0F}) {
		Shape(
			DrawShape::Quad,
			{size.x, 0.0F, size.y},
			glm::translate(glm::mat4(1.0F), at),
			material,
			glm::length(size)
		);
	}

	void Line(const glm::vec3 from, const glm::vec3 to, const core::Rgba color) {
		Frame().lines.push_back({.from = from, .to = to, .color = color});
	}

	[[nodiscard]] std::unique_ptr<GoldenFrame> Take() { return std::move(golden_); }

private:
	static constexpr flecs::entity_t kFirstAsset = 500;
	static constexpr flecs::entity_t kFirstEntity = 1000;

	[[nodiscard]] RenderFrame& Frame() const { return golden_->frame; }

	std::unique_ptr<GoldenFrame> golden_;
};

glm::mat4 Place(const glm::vec3 at, const float yaw_degrees = 0.0F, const float pitch_degrees = 0.0F) {
	glm::mat4 transform = glm::translate(glm::mat4(1.0F), at);
	transform = glm::rotate(transform, glm::radians(yaw_degrees), {0.0F, 1.0F, 0.0F});
	return glm::rotate(transform, glm::radians(pitch_degrees), {1.0F, 0.0F, 0.0F});
}

void Rough(Builder& b) {
	b.Camera({2.0F, 1.6F, 3.4F}, {0.0F, 0.4F, -1.0F});
	b.Sun();
	const flecs::entity_t checker = b.Checker(256, 4, assets::TextureFilter::Mipmapped);
	b.Floor({4.0F, 12.0F}, b.Material(Color(255, 255, 255), checker), {0.0F, 0.0F, -3.0F});
	b.Shape(
		DrawShape::Cube,
		glm::vec3(1.0F),
		Place({-0.4F, 0.6F, 0.0F}, 35.0F, 20.0F),
		b.Material(Color(200, 60, 50)),
		0.9F
	);
	b.Shape(DrawShape::Sphere, glm::vec3(0.5F), Place({0.8F, 0.5F, 0.6F}), b.Material(Color(90, 170, 90)), 0.5F);
}

void DepthMsaaEdges(Builder& b) {
	b.Camera({2.2F, 1.8F, 3.2F}, {0.0F, 0.4F, 0.0F});
	b.Sun();
	b.Floor({6.0F, 6.0F}, b.Material(Color(120, 120, 130)));
	b.Shape(DrawShape::Cube, glm::vec3(1.2F), Place({-0.25F, 0.6F, 0.0F}, 25.0F), b.Material(Color(200, 60, 50)), 1.1F);
	b.Shape(
		DrawShape::Cube,
		glm::vec3(1.0F),
		Place({0.35F, 0.7F, 0.2F}, 60.0F, 30.0F),
		b.Material(Color(70, 180, 80)),
		0.9F
	);
	b.Shape(
		DrawShape::Cube,
		{0.05F, 1.6F, 0.05F},
		Place({1.1F, 0.8F, -0.6F}, 10.0F),
		b.Material(Color(60, 90, 220)),
		0.8F
	);
}

void TextureFiltering(Builder& b) {
	b.Camera({0.0F, 1.4F, 2.6F}, {0.0F, 0.0F, -0.5F});
	const glm::vec2 size{1.4F, 4.0F};
	const uint32_t nearest = b.Material(Color(255, 255, 255), b.Checker(8, 1, assets::TextureFilter::Nearest), true);
	const uint32_t linear = b.Material(Color(255, 255, 255), b.Checker(8, 1, assets::TextureFilter::Linear), true);
	b.Floor(size, nearest, {-0.75F, 0.0F, -0.5F});
	b.Floor(size, linear, {0.75F, 0.0F, -0.5F});
}

void DerivativesNormals(Builder& b) {
	b.Camera({0.0F, 1.2F, 3.0F}, {0.0F, 0.4F, -2.0F});
	b.Sun();
	b.PointLight({0.9F, 1.0F, 1.0F}, Color(255, 150, 60), 4.0F);
	const flecs::entity_t checker = b.Checker(256, 2, assets::TextureFilter::Mipmapped);
	b.Floor({6.0F, 20.0F}, b.Material(Color(255, 255, 255), checker), {0.0F, 0.0F, -8.0F});
	b.Shape(DrawShape::Sphere, glm::vec3(0.6F), Place({-0.6F, 0.6F, 0.0F}), b.Material(Color(220, 220, 220)), 0.6F);
	b.Shape(
		DrawShape::Capsule,
		{0.3F, 0.8F, 0.3F},
		Place({0.7F, 0.7F, -0.3F}, 0.0F, 70.0F),
		b.Material(Color(200, 160, 90)),
		0.8F
	);
}

void TranslucentOrder(Builder& b) {
	b.Camera({0.0F, 1.2F, 3.6F}, {0.0F, 0.5F, 0.0F});
	b.Sun();
	b.Shape(DrawShape::Cube, {2.4F, 1.6F, 0.2F}, Place({0.0F, 0.8F, -1.6F}), b.Material(Color(230, 230, 230)), 1.5F);
	// Listed front to back, the opposite of the order they must blend in.
	const uint32_t translucent = render::draw_flags::kTranslucent;
	b.Shape(
		DrawShape::Cube,
		glm::vec3(0.7F),
		Place({-0.35F, 0.6F, 0.8F}),
		b.Material(Color(220, 40, 40, kSeeThrough)),
		0.6F,
		translucent
	);
	b.Shape(
		DrawShape::Cube,
		glm::vec3(0.7F),
		Place({0.0F, 0.7F, 0.0F}),
		b.Material(Color(40, 200, 60, kSeeThrough)),
		0.6F,
		translucent
	);
	b.Shape(
		DrawShape::Cube,
		glm::vec3(0.7F),
		Place({0.35F, 0.8F, -0.8F}),
		b.Material(Color(50, 80, 230, kSeeThrough)),
		0.6F,
		translucent
	);
}

void Lines(Builder& b) {
	b.Camera({2.0F, 2.2F, 3.4F}, {0.0F, 0.3F, 0.0F});
	b.Sun();
	b.Shape(DrawShape::Cube, glm::vec3(1.0F), Place({0.0F, 0.5F, 0.0F}, 20.0F), b.Material(Color(90, 90, 110)), 0.9F);
	constexpr float kHalf = 2.0F;
	constexpr float kStep = 0.5F;
	constexpr int kGridLines = 9;
	for (int i = 0; i < kGridLines; ++i) {
		const float at = -kHalf + static_cast<float>(i) * kStep;
		b.Line({at, 0.0F, -kHalf}, {at, 0.0F, kHalf}, Color(150, 150, 150));
		b.Line({-kHalf, 0.0F, at}, {kHalf, 0.0F, at}, Color(150, 150, 150));
	}
	b.Line({-1.8F, 0.5F, 0.0F}, {1.8F, 0.5F, 0.0F}, Color(255, 60, 60));
	b.Line({0.0F, 0.5F, -1.8F}, {0.0F, 0.5F, 1.8F}, Color(60, 120, 255));
	b.Line({0.0F, -0.2F, 0.0F}, {0.0F, 1.8F, 0.0F}, Color(60, 255, 90));
	b.Line({-1.8F, 1.6F, -1.8F}, {1.8F, 0.2F, 1.8F}, Color(255, 230, 40, 128));
}

// Each golden's builder, by name.
struct GoldenEntry {
	std::string_view name;
	void (*build)(Builder&);
	bool per_adapter{false};
};
constexpr std::array<GoldenEntry, 6> kGoldens = {{
	{"rough", Rough},
	{"depth_msaa_edges", DepthMsaaEdges},
	{"texture_filtering", TextureFiltering},
	{"derivatives_normals", DerivativesNormals},
	{"translucent_order", TranslucentOrder},
	// Which pixels a 1-pixel line covers isn't pinned down by WebGPU: the measurement (README.md) found SwiftShader's
	// lines a pixel over from WARP's, so lines keep a golden per adapter.
	{"lines", Lines, true},
}};

} // namespace

std::vector<std::string_view> GoldenNames() {
	std::vector<std::string_view> names;
	for (const GoldenEntry& entry : kGoldens) {
		names.push_back(entry.name);
	}
	return names;
}

std::unique_ptr<GoldenFrame> MakeGoldenFrame(const std::string_view name) {
	for (const GoldenEntry& entry : kGoldens) {
		if (entry.name == name) {
			Builder builder(name);
			entry.build(builder);
			auto golden = builder.Take();
			golden->per_adapter = entry.per_adapter;
			return golden;
		}
	}
	return nullptr;
}

} // namespace render_images
