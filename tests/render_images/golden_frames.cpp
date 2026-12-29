#include "golden_frames.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "engine/assets/image_file.hpp"
#include "harness.hpp"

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
		Frame().settings.canvas = {kWidth, kHeight}; // the whole surface, unless Window says otherwise
		// The same on every target: the default map size is smaller on the web.
		Frame().post_process.bloom = 0.0F; // its own goldens turn it on, so the others show their one feature
		Frame().settings.shadow_cascades = 4;
		Frame().settings.shadow_map_size = 1024;
		Frame().settings.shadow_atlas_size = 2048;
	}

	[[nodiscard]] RenderFrame& Frame() const { return golden_->frame; }

	// Draws the Frame into a `width` x `height` window instead, which the Canvas is letterboxed into.
	void Window(const uint32_t width, const uint32_t height) {
		golden_->width = width;
		golden_->height = height;
	}

	void ClearColor(const core::Rgba color) { Frame().settings.clear_color = color; }

	// The Frame's 2D list: `list`'s commands, in Canvas units.
	void Canvas(const draw2d::DrawList& list) { Frame().canvas = list.commands; }

	void Camera(const glm::vec3 eye, const glm::vec3 target) {
		const float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
		Frame().views.push_back({
			.id = 1,
			.view = glm::lookAt(eye, target, {0.0F, 1.0F, 0.0F}),
			.proj = glm::perspective(glm::radians(kFovDegrees), aspect, render::kClipNear, render::kClipFar),
			.viewport = {0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight)},
		});
	}

	void
	Sun(const glm::vec3 direction = {-0.5F, -1.0F, -0.35F},
		const bool casts_shadows = false,
		const float shadow_distance = 80.0F) {
		Frame().lights.push_back({
			.kind = render::LightKind::Directional,
			.id = 2,
			.direction = glm::normalize(direction),
			.color = Color(255, 244, 214),
			.casts_shadows = casts_shadows,
			.shadow_distance = shadow_distance,
		});
	}

	void Environment(const render::Environment& light) {
		Frame().environment = {
			.sky = light.sky,
			.horizon = light.horizon,
			.ground = light.ground,
			.intensity = light.intensity,
			.rotation = light.rotation,
			.draw_background = light.draw_background,
			.version = 1,
		};
	}

	// The shared test image as the Environment.
	void SkyImage(const render::Environment& light) {
		Environment(light);
		const std::filesystem::path file = GetOptions().assets / "textures/environment/test_sky.hdr";
		golden_->images.push_back(assets::FileImageData(assets::DecodeImageFile(file.string())));
		const flecs::entity_t id = kFirstAsset + golden_->images.size();
		Frame().assets.push_back({.id = id, .kind = assets::AssetType::Texture, .data = &golden_->images.back()});
		Frame().environment.image = id;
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

	void SpotLight(
		const glm::vec3 position,
		const glm::vec3 target,
		const core::Rgba color,
		const float range,
		const render::SpotCone cone
	) {
		PointLight(position, color, range);
		render::RenderLight& light = Frame().lights.back();
		light.kind = render::LightKind::Spot;
		light.direction = glm::normalize(target - position);
		light.cone = cone;
	}

	// A square checker texture of `size` texels in cells of `cell` texels; its dark cells have alpha `dark_alpha`.
	flecs::entity_t
	Checker(const int size, const int cell, const assets::TextureFilter filter, const uint8_t dark_alpha = kOpaque) {
		assets::ImageData& image = golden_->images.emplace_back();
		image.width = size;
		image.height = size;
		image.version = 1;
		image.sampler = {.filter = filter, .wrap = assets::TextureWrap::Repeat};
		image.rgba.resize(static_cast<size_t>(size) * size * 4);
		for (int y = 0; y < size; ++y) {
			for (int x = 0; x < size; ++x) {
				const bool dark = ((x / cell) + (y / cell)) % 2 == 1;
				const core::Rgba texel = dark ? Color(40, 60, 150, dark_alpha) : Color(235, 225, 190);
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

	// A square texture of `size` texels, each `texel` of its column and row.
	flecs::entity_t Image(const int size, const assets::TextureFilter filter, core::Rgba (*texel)(int x, int y)) {
		const flecs::entity_t id = Checker(size, 1, filter);
		std::vector<uint8_t>& rgba = golden_->images.back().rgba;
		rgba.clear();
		for (int i = 0; i < size * size; ++i) {
			const core::Rgba c = texel(i % size, i / size);
			rgba.insert(rgba.end(), {c.r, c.g, c.b, c.a});
		}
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

	// Any material entry, for a part material Asset or an entity's material with overrides.
	uint32_t MaterialOf(const render::RenderMaterial& material) {
		Frame().materials.push_back(material);
		return static_cast<uint32_t>(Frame().materials.size() - 1);
	}

	// A mesh Asset of `quads` (each four corners, counter-clockwise seen from its front), one part per quad, with uv0
	// across each quad and, unless `colors` is empty, one vertex color a quad. Returns its Asset id.
	flecs::entity_t
	Mesh(const std::vector<std::array<glm::vec3, 4>>& quads, const std::vector<glm::vec4>& colors = {}) {
		assets::MeshAsset& mesh = golden_->meshes.emplace_back();
		assets::MeshParts& parts = golden_->mesh_parts.emplace_back();
		constexpr std::array<glm::vec2, 4> kCornerUvs = {{{0, 1}, {1, 1}, {1, 0}, {0, 0}}};
		for (const auto& quad : quads) {
			const auto first = static_cast<uint32_t>(mesh.positions.size());
			const glm::vec3 normal = glm::normalize(glm::cross(quad[1] - quad[0], quad[2] - quad[0]));
			for (size_t corner = 0; corner < 4; ++corner) {
				mesh.positions.push_back(quad[corner]);
				mesh.normals.push_back(normal);
				mesh.uv0.push_back(kCornerUvs[corner]);
			}
			parts.parts.push_back({
				.first_index = static_cast<uint32_t>(mesh.indices.size()),
				.index_count = 6,
				.bounds = assets::MeshBounds::Around(quad),
			});
			mesh.indices.insert(mesh.indices.end(), {first, first + 1, first + 2, first, first + 2, first + 3});
			if (!colors.empty()) mesh.colors.insert(mesh.colors.end(), 4, colors[first / 4]);
		}
		const flecs::entity_t id = kFirstAsset + 100 + golden_->meshes.size();
		Frame().assets.push_back({.id = id, .kind = assets::AssetType::Mesh, .model = &mesh, .parts = &parts});
		return id;
	}

	// A model file's mesh Asset holding `mesh` as it is (streams, joints, weights, skin), one part over every index.
	flecs::entity_t ModelMesh(assets::MeshAsset mesh) {
		assets::MeshAsset& stored = golden_->meshes.emplace_back(std::move(mesh));
		assets::MeshParts& parts = golden_->mesh_parts.emplace_back();
		parts.parts.push_back({
			.index_count = static_cast<uint32_t>(stored.indices.size()),
			.bounds = assets::MeshBounds::Around(stored.positions),
		});
		const flecs::entity_t id = kFirstAsset + 100 + golden_->meshes.size();
		Frame().assets.push_back({.id = id, .kind = assets::AssetType::Mesh, .model = &stored, .parts = &parts});
		return id;
	}

	// A skins entry posing `entity`'s model of `mesh` with `joints` (model space) at pose `version`; returns its index.
	uint32_t Pose(
		const flecs::entity_t entity,
		const flecs::entity_t mesh,
		const std::vector<glm::mat4>& joints,
		const uint32_t version
	) {
		Frame().skins.push_back({
			.entity = entity,
			.mesh = mesh,
			.joint_offset = static_cast<uint32_t>(Frame().joint_matrices.size()),
			.joint_count = static_cast<uint32_t>(joints.size()),
			.pose_version = version,
		});
		for (const glm::mat4& joint : joints) {
			Frame().joint_matrices.push_back(render::ToJointMatrix(joint));
		}
		return static_cast<uint32_t>(Frame().skins.size() - 1);
	}

	// Part `part` of mesh `mesh`, drawn with the entity's `material` over the part's `part_material`, posed by skins
	// entry `extra` (kNoExtra for none).
	void MeshPart(
		const flecs::entity_t mesh,
		const uint32_t part,
		const glm::mat4& transform,
		const uint32_t material,
		const uint32_t part_material,
		const flecs::entity_t entity,
		const uint32_t extra = render::kNoExtra,
		const uint32_t flags = 0
	) {
		Frame().draws.push_back(
			DrawItem{
				.shape = DrawShape::Mesh,
				.mesh = mesh,
				.material = material,
				.transform = transform,
				.bounds = {.center = glm::vec3(transform[3]), .radius = 1.5F},
				.flags = flags,
				.entity = entity,
				.part = part,
				.extra = extra,
				.part_material = part_material,
			}
		);
	}

	void Line(const glm::vec3 from, const glm::vec3 to, const core::Rgba color) {
		Frame().lines.push_back({.from = from, .to = to, .color = color});
	}

	// The engine's own font, as a world lists it: a runtime font Asset (no path) with its metrics. Returns its id.
	flecs::entity_t AddEngineFont() {
		const font::FontMetrics& metrics =
			golden_->fonts.emplace_back(font::ReadFontMetrics(font::EngineFontFile()).value_or(font::FontMetrics{}));
		const flecs::entity_t id = kFirstFont + golden_->fonts.size();
		Frame().assets.push_back({.id = id, .kind = assets::AssetType::Font, .data = &metrics});
		return id;
	}

	[[nodiscard]] const font::FontMetrics& Metrics(const flecs::entity_t font) const {
		return golden_->fonts[font - kFirstFont - 1];
	}

	[[nodiscard]] std::unique_ptr<GoldenFrame> Take() { return std::move(golden_); }

private:
	static constexpr flecs::entity_t kFirstAsset = 500;
	static constexpr flecs::entity_t kFirstFont = 900;
	static constexpr flecs::entity_t kFirstEntity = 1000;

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

void MeshOverrides(Builder& b) {
	b.Camera({0.0F, 1.3F, 4.2F}, {0.0F, 1.3F, 0.0F});
	b.Sun();
	// Three stacked quads 0.6 wide: the bottom and middle face the camera, the top faces away (seen only double-sided).
	constexpr float kHalf = 0.3F;
	const auto quad = [](const float y0, const float y1, const bool facing) {
		const glm::vec3 left0{-kHalf, y0, 0.0F};
		const glm::vec3 right0{kHalf, y0, 0.0F};
		const glm::vec3 right1{kHalf, y1, 0.0F};
		const glm::vec3 left1{-kHalf, y1, 0.0F};
		return facing ? std::array{left0, right0, right1, left1} : std::array{right0, left0, left1, right1};
	};
	const flecs::entity_t mesh = b.Mesh({quad(0.0F, 0.4F, true), quad(0.4F, 0.8F, true), quad(0.8F, 1.2F, false)});

	// The part material Assets, as the file authored them: plain orange, a green cutout checker, plain orange.
	const flecs::entity_t cutout = b.Checker(8, 2, assets::TextureFilter::Nearest, 0);
	const uint32_t orange = b.MaterialOf({.fields = {.color = Color(230, 120, 60)}});
	const uint32_t green = b.MaterialOf({.fields = {.color = Color(120, 220, 140)}, .albedo = cutout});
	const std::array part_materials = {orange, green, orange};

	const flecs::entity_t albedo = b.Checker(16, 4, assets::TextureFilter::Nearest);
	const core::Rgba white = Color(255, 255, 255);
	const std::array<render::RenderMaterial, 6> overrides = {{
		{.fields = {.color = white}},                       // as authored
		{.fields = {.color = Color(80, 160, 255)}},         // color multiplies
		{.fields = {.color = white}, .albedo = albedo},     // albedo replaces
		{.fields = {.color = white, .double_sided = true}}, // the top quad shows
		{.fields = {.color = white, .unlit = true}},        // flat colors
		{.fields = {.color = white, .alpha_cutoff = 0.5F}}, // the checker's dark cells cut out
	}};
	for (size_t i = 0; i < overrides.size(); ++i) {
		const float x = -1.0F + static_cast<float>(i % 3);
		const float y = i < 3 ? 1.4F : 0.0F;
		const uint32_t material = b.MaterialOf(overrides[i]);
		for (uint32_t part = 0; part < part_materials.size(); ++part) {
			b.MeshPart(mesh, part, Place({x, y, 0.0F}), material, part_materials[part], 2000 + i);
		}
	}
}

// A square column 0.3 wide and 2 tall standing on the origin, skinned on two joints: Root at the origin and Tip 1 up.
// Its vertices below 0.5 follow Root, those above 1.5 follow Tip, and the ring at 1 weighs half on each, so a bent Tip
// curves the column smoothly. Each side has its own vertices and flat normal; the top is capped.
assets::MeshAsset TwoJointColumn() {
	constexpr float kHalf = 0.15F;
	constexpr std::array<float, 5> kRings = {0.0F, 0.5F, 1.0F, 1.5F, 2.0F};
	const auto tip_weight = [](const float y) { return std::clamp(y - 0.5F, 0.0F, 1.0F); };
	assets::MeshAsset mesh;
	const auto vertex = [&](const glm::vec3 position, const glm::vec3 normal) {
		const float tip = tip_weight(position.y);
		mesh.positions.push_back(position);
		mesh.normals.push_back(normal);
		mesh.joints.emplace_back(0, 1, 0, 0);
		mesh.weights.emplace_back(1.0F - tip, tip, 0.0F, 0.0F);
	};
	// Each side, from its left corner to its right seen from outside, and the way it faces.
	const std::array<std::array<glm::vec2, 2>, 4> sides = {{
		{{{-kHalf, kHalf}, {kHalf, kHalf}}},   // +z
		{{{kHalf, kHalf}, {kHalf, -kHalf}}},   // +x
		{{{kHalf, -kHalf}, {-kHalf, -kHalf}}}, // -z
		{{{-kHalf, -kHalf}, {-kHalf, kHalf}}}, // -x
	}};
	for (const auto& [left, right] : sides) {
		const glm::vec3 normal = glm::normalize(glm::vec3((left.x + right.x), 0.0F, (left.y + right.y)));
		const auto first = static_cast<uint32_t>(mesh.positions.size());
		for (const float y : kRings) {
			vertex({left.x, y, left.y}, normal);
			vertex({right.x, y, right.y}, normal);
		}
		for (uint32_t ring = 0; ring + 1 < kRings.size(); ++ring) {
			const uint32_t a = first + ring * 2; // bottom left
			mesh.indices.insert(mesh.indices.end(), {a, a + 1, a + 3, a, a + 3, a + 2});
		}
	}
	const auto top = static_cast<uint32_t>(mesh.positions.size());
	for (const glm::vec2 corner : {glm::vec2{-kHalf, kHalf}, {kHalf, kHalf}, {kHalf, -kHalf}, {-kHalf, -kHalf}}) {
		vertex({corner.x, kRings.back(), corner.y}, {0.0F, 1.0F, 0.0F});
	}
	mesh.indices.insert(mesh.indices.end(), {top, top + 1, top + 2, top, top + 2, top + 3});
	mesh.uv0.assign(mesh.positions.size(), glm::vec2(0.0F));
	mesh.colors.assign(mesh.positions.size(), glm::vec4(1.0F));
	mesh.skin = assets::MeshSkin{
		.joint_names = {"Root", "Tip"},
		.parents = {-1, 0},
		.inverse_binds = {glm::mat4(1.0F), glm::translate(glm::mat4(1.0F), {0.0F, -1.0F, 0.0F})},
		.rest_pose = {{}, {.translation = {0.0F, 1.0F, 0.0F}}},
		.joint_radii = {1.5F, 1.1F},
	};
	return mesh;
}

// The 2D list in a window wider than the Canvas: drawn at twice its units, with black bars left and right. Filled and
// rounded rects, both kinds of outline, lines, circles (one translucent), a triangle, a tiled texture, and a clip that
// cuts a circle. No 3D view: the Canvas shows its clear color.
// A ramp from -8 stops (left) to +8 in half stops, 5 pixels each, in gray above and blue below: the bands of the
// false-color view, each step a quarter stop inside its band. The clear color under them is middle gray and stays so,
// though the exposure is 1.
void FalseColor(Builder& b) {
	constexpr int kSteps = 32;
	constexpr float kHalfWidth = kWidth / 2.0F;
	constexpr float kHalfHeight = kHeight / 2.0F;
	constexpr float kStepWidth = static_cast<float>(kWidth) / kSteps;
	constexpr float kBrightestStop = 7.75F;
	const auto light_at = [](const float stops) { return 0.18F * std::exp2(stops); };

	RenderFrame& frame = b.Frame();
	frame.settings.false_color = true;
	frame.post_process.exposure = 1.0F;
	b.ClearColor(Color(118, 118, 118));
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(glm::vec3{0.0F, 0.0F, 10.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 1.0F, 0.0F}),
		.proj = glm::ortho(-kHalfWidth, kHalfWidth, -kHalfHeight, kHalfHeight, render::kClipNear, render::kClipFar),
		.projection = render::Projection::Orthographic,
		.viewport = {0, 0, static_cast<int>(kWidth), static_cast<int>(kHeight)},
	});
	// Each step is black and gives off its light, so nothing else adds to it.
	std::vector<std::array<glm::vec3, 4>> quads;
	std::vector<uint32_t> materials;
	for (const bool blue : {false, true}) {
		const float top = blue ? 0.0F : kHalfHeight;
		const float bottom = blue ? -40.0F : 0.0F;
		for (int i = 0; i < kSteps; ++i) {
			const float left = static_cast<float>(i) * kStepWidth - kHalfWidth;
			const float right = left + kStepWidth;
			quads.push_back({{{left, bottom, 0}, {right, bottom, 0}, {right, top, 0}, {left, top, 0}}});
			materials.push_back(b.MaterialOf({
				.fields = {
					.color = Color(0, 0, 0),
					.unlit = true,
					.emissive = blue ? Color(0, 0, 255) : Color(255, 255, 255),
					.emissive_strength = light_at(kBrightestStop - 1.0F - 0.5F * static_cast<float>(kSteps - 1 - i)),
				},
			}));
		}
	}
	const flecs::entity_t mesh = b.Mesh(quads);
	for (uint32_t part = 0; part < quads.size(); ++part) {
		b.MeshPart(mesh, part, glm::mat4(1.0F), materials[part], render::kNoPartMaterial, 1);
		frame.draws.back().bounds.radius = kWidth;
	}
}

void Canvas2D(Builder& b) {
	b.Window(360, 240); // the 160 x 120 Canvas at 2x, 20 pixels of bar either side
	b.ClearColor(Color(30, 40, 60));
	const flecs::entity_t checker = b.Checker(8, 2, assets::TextureFilter::Nearest);
	draw2d::DrawList list;
	list.PushRoundedRect({.x = 8, .y = 8, .w = 70, .h = 46}, 0.3F, Color(255, 255, 255, 110)); // a translucent panel
	list.PushRoundedRectLines({.x = 8, .y = 8, .w = 70, .h = 46}, 0.3F, 2.0F, Color(240, 200, 80));
	list.PushRect({.x = 90, .y = 8, .w = 30, .h = 20}, Color(200, 50, 50));
	list.PushRectLines({.x = 126, .y = 8, .w = 28, .h = 20}, 3.0F, Color(60, 200, 90));
	list.PushLine({12, 70}, {70, 100}, 3.0F, Color(250, 230, 60));
	list.PushLine({12, 110}, {70, 66}, 1.0F, Color(255, 255, 255));
	list.PushCircle({100, 60}, 14.0F, Color(70, 110, 230));
	list.PushCircle({112, 70}, 10.0F, Color(255, 255, 255, 128));
	list.PushTriangle({128, 36}, {154, 36}, {141, 60}, Color(250, 140, 40));
	list.PushTexturedRect(
		checker,
		{.x = 20, .y = 20, .w = 24, .h = 24},
		{.x = 0, .y = 0, .w = 16, .h = 16},
		Color(255, 255, 255)
	);
	list.PushBeginClip({.x = 84, .y = 88, .w = 60, .h = 24});
	list.PushCircle({114, 100}, 20.0F, Color(220, 60, 200)); // cut flat at the clip's top and bottom
	list.PushEndClip();
	list.PushRect({.x = 150, .y = 100, .w = 30, .h = 10}, Color(255, 255, 255)); // reaches past the Canvas: cut at it
	b.Canvas(list);
}

// Text in a window wider than the Canvas, drawn at twice its units: the engine's font at 8, 12, 20 and 36 units from
// one SDF atlas, a label centered on a button by MeasureText (draw equals measure, so it sits in the middle),
// translucent text over a stripe, and text cut by a clip.
void Text(Builder& b) {
	b.Window(360, 240); // the 160 x 120 Canvas at 2x, 20 pixels of bar either side
	b.ClearColor(Color(30, 40, 60));
	const flecs::entity_t inter = b.AddEngineFont();
	const core::Rgba white = Color(255, 255, 255);
	draw2d::DrawList list;
	list.PushText("Small 8: sharp at any size.", 4, 4, 8.0F, white, inter);
	list.PushText("Twelve AVATAR \xC3\xA9t\xC3\xA9", 4, 14, 12.0F, Color(250, 220, 120), inter);
	list.PushText("Sized 20", 4, 28, 20.0F, white, inter);
	list.PushText("Wg", 104, 22, 36.0F, Color(120, 200, 255), inter);

	// A button with its label centered by its measured width.
	const core::Rect button{.x = 4, .y = 60, .w = 80, .h = 22};
	constexpr float kLabel = 14.0F;
	const float width = font::MeasureText(b.Metrics(inter), "Perlin", kLabel);
	list.PushRoundedRect(button, 0.3F, Color(70, 90, 140));
	list.PushText(
		"Perlin",
		button.x + (button.w - width) * 0.5F,
		button.y + (button.h - kLabel) * 0.5F,
		kLabel,
		white,
		inter
	);

	list.PushRect({.x = 90, .y = 64, .w = 66, .h = 12}, Color(200, 60, 60));
	list.PushText("see-through", 92, 64, 12.0F, Color(255, 255, 255, 120), inter);

	list.PushBeginClip({.x = 4, .y = 94, .w = 100, .h = 8});
	list.PushText("Clipped text, top and bottom", 4, 90, 14.0F, white, inter);
	list.PushEndClip();
	b.Canvas(list);
}

void SkinnedBend(Builder& b) {
	b.Camera({0.0F, 1.4F, 4.0F}, {0.0F, 1.0F, 0.0F});
	b.Sun();
	b.Floor({4.0F, 2.0F}, b.Material(Color(120, 120, 130)));
	const flecs::entity_t mesh = b.ModelMesh(TwoJointColumn());
	const uint32_t material = b.Material(Color(220, 140, 70));
	// Left: no skins entry, so it stands in its bind pose. Right: Tip bent 60 degrees toward -x about z.
	b.MeshPart(mesh, 0, Place({-0.8F, 0.0F, 0.0F}), material, render::kNoPartMaterial, 2000);
	const glm::mat4 tip =
		glm::rotate(glm::translate(glm::mat4(1.0F), {0.0F, 1.0F, 0.0F}), glm::radians(60.0F), {0.0F, 0.0F, 1.0F});
	const uint32_t pose = b.Pose(2001, mesh, {glm::mat4(1.0F), tip}, 1);
	b.MeshPart(mesh, 0, Place({0.6F, 0.0F, 0.0F}), material, render::kNoPartMaterial, 2001, pose);
}

void SunShadows(Builder& b) {
	b.Camera({0.0F, 5.2F, 5.4F}, {0.0F, 0.2F, 0.2F});
	b.Sun({-0.45F, -0.8F, 0.75F}, true); // from behind on the right, so shadows fall toward the camera
	constexpr uint32_t kCasts = render::draw_flags::kCastsShadow;
	b.Floor({9.0F, 9.0F}, b.Material(Color(190, 190, 195)));

	// Right: a standing cutout checker, whose shadow has its holes.
	constexpr float kHalf = 0.8F;
	const flecs::entity_t panel = b.Mesh({
		{{{-kHalf, 0.0F, 0.0F}, {kHalf, 0.0F, 0.0F}, {kHalf, 2.0F * kHalf, 0.0F}, {-kHalf, 2.0F * kHalf, 0.0F}}},
	});
	const uint32_t cutout = b.MaterialOf({
		.fields = {.color = Color(120, 220, 140), .alpha_cutoff = 0.5F},
		.albedo = b.Checker(8, 2, assets::TextureFilter::Nearest, 0),
	});
	b.MeshPart(
		panel,
		0,
		Place({2.0F, 0.0F, -0.8F}),
		cutout,
		render::kNoPartMaterial,
		2000,
		render::kNoExtra,
		kCasts | render::draw_flags::kDoubleSided
	);

	// Middle: a column bent by the skinning pass, whose shadow bends with it.
	const flecs::entity_t column = b.ModelMesh(TwoJointColumn());
	const glm::mat4 tip =
		glm::rotate(glm::translate(glm::mat4(1.0F), {0.0F, 1.0F, 0.0F}), glm::radians(70.0F), {0.0F, 0.0F, 1.0F});
	const uint32_t pose = b.Pose(2001, column, {glm::mat4(1.0F), tip}, 1);
	b.MeshPart(
		column,
		0,
		Place({0.6F, 0.0F, -0.4F}),
		b.Material(Color(220, 140, 70)),
		render::kNoPartMaterial,
		2001,
		pose,
		kCasts
	);

	// Left: a cube on a box, which its shadow falls on.
	b.Shape(
		DrawShape::Cube,
		{1.8F, 0.6F, 1.6F},
		Place({-2.0F, 0.3F, -0.6F}),
		b.Material(Color(90, 120, 200)),
		1.3F,
		kCasts
	);
	b.Shape(
		DrawShape::Cube,
		glm::vec3(0.6F),
		Place({-1.7F, 0.9F, -1.0F}),
		b.Material(Color(200, 60, 50)),
		0.6F,
		kCasts
	);
	// Out of view above: only its shadow is in view, at the bottom.
	b.Shape(
		DrawShape::Sphere,
		glm::vec3(0.6F),
		Place({3.6F, 6.4F, -4.0F}),
		b.Material(Color(255, 255, 255)),
		0.6F,
		kCasts
	);
}

// The filter up close: maps of few, large texels, so the soft edge is many pixels wide.
void ShadowPcfEdge(Builder& b) {
	b.Frame().settings.shadow_cascades = 1;
	b.Frame().settings.shadow_map_size = 256;
	b.Camera({0.0F, 2.6F, 2.2F}, {0.0F, 0.0F, 0.0F});
	b.Sun({-0.3F, -1.0F, 0.45F}, true, 8.0F);
	b.Floor({9.0F, 9.0F}, b.Material(Color(190, 190, 195)));
	b.Shape(
		DrawShape::Cube,
		glm::vec3(0.7F),
		glm::rotate(Place({0.3F, 0.35F, -0.3F}), glm::radians(25.0F), {0.0F, 1.0F, 0.0F}),
		b.Material(Color(200, 90, 60)),
		0.7F,
		render::draw_flags::kCastsShadow
	);
}

// A row of posts running away across the cascades' boundaries, each cascade in its color: the dithered bands between
// them, and shadows that run through unbroken.
void ShadowCascadeBand(Builder& b) {
	b.Frame().settings.color_cascades = true;
	b.Camera({0.0F, 2.5F, 6.0F}, {0.0F, 0.0F, -4.0F});
	b.Sun({-0.9F, -1.0F, -0.1F}, true, 40.0F);
	b.Floor({60.0F, 80.0F}, b.Material(Color(190, 190, 195)));
	const uint32_t post = b.Material(Color(220, 220, 220));
	for (int i = 0; i < 4; ++i) {
		const float z = 3.0F - 6.0F * static_cast<float>(i);
		b.Shape(
			DrawShape::Cube,
			{0.3F, 1.6F, 0.3F},
			Place({0.6F, 0.8F, z}),
			post,
			0.9F,
			render::draw_flags::kCastsShadow
		);
	}
}

// Thin and small shapes lit far past white on a dark wall: their antialiased edges stay thin and smooth, since each
// sample is tone-mapped before the average. Averaged first, any pixel they touch would be white.
void BrightEdge(Builder& b) {
	b.Camera({0.0F, 0.0F, 4.0F}, {0.0F, 0.0F, 0.0F});
	b.Sun({0.0F, 0.0F, -1.0F});
	b.Frame().lights.back().intensity = 20.0F;
	// A rough metal, so the wall has no highlight: this much light makes any other black surface's a bright one.
	const uint32_t wall = b.MaterialOf({.fields = {.color = Color(4, 4, 6), .metallic = 1.0F, .roughness = 1.0F}});
	b.Shape(DrawShape::Cube, {8.0F, 8.0F, 0.1F}, Place({0.0F, 0.0F, -0.5F}), wall, 6.0F);
	const uint32_t white = b.Material(Color(255, 250, 240));
	const auto tilted = [](const glm::vec3 at, const float degrees) {
		return glm::rotate(Place(at), glm::radians(degrees), {0.0F, 0.0F, 1.0F});
	};
	b.Shape(DrawShape::Cube, {2.6F, 0.05F, 0.05F}, tilted({-0.2F, 0.7F, 0.0F}, 7.0F), white, 1.4F);
	b.Shape(DrawShape::Cube, glm::vec3(0.6F), tilted({-0.8F, -0.4F, 0.0F}, 20.0F), white, 0.6F);
	b.Shape(DrawShape::Sphere, glm::vec3(0.05F), Place({0.5F, -0.3F, 0.0F}), white, 0.05F);
	b.Shape(DrawShape::Sphere, glm::vec3(0.02F), Place({0.9F, -0.3F, 0.0F}), white, 0.02F);
}

// A floor and a sphere under two spot lights: one straight down with a wide soft edge, one aslant whose edge is nearly
// hard, which reaches the sphere's side and stretches over the floor.
void SpotCones(Builder& b) {
	b.Camera({0.0F, 3.4F, 3.6F}, {0.0F, 0.0F, 0.0F});
	b.Sun();
	b.Frame().lights.back().intensity = 0.0F;
	b.Environment(render::Environment::Constant(Color(150, 170, 220), 0.1F));
	const uint32_t gray = b.Material(Color(200, 200, 200));
	b.Floor({8.0F, 8.0F}, gray);
	b.Shape(DrawShape::Sphere, glm::vec3(0.35F), Place({0.75F, 0.35F, 0.0F}), gray, 0.35F);
	b.SpotLight({-1.0F, 2.0F, 0.0F}, {-1.0F, 0.0F, 0.0F}, Color(255, 220, 160), 6.0F, {.inner = 10.0F, .outer = 26.0F});
	b.SpotLight({2.4F, 1.6F, 0.9F}, {0.75F, 0.2F, 0.0F}, Color(110, 170, 255), 6.0F, {.inner = 17.0F, .outer = 18.0F});
}

// A spot light from the front left, as a lamp on a stand would shine: shadows that grow away from it over the floor and
// up a wall, in the cone's soft edge.
void SpotShadow(Builder& b) {
	constexpr uint32_t kCasts = render::draw_flags::kCastsShadow;
	b.Camera({0.0F, 3.0F, 4.6F}, {0.0F, 0.5F, -0.4F});
	b.Sun();
	b.Frame().lights.back().intensity = 0.15F;
	const uint32_t gray = b.Material(Color(200, 200, 200));
	b.Floor({8.0F, 8.0F}, gray);
	b.Shape(DrawShape::Cube, {6.0F, 2.4F, 0.2F}, Place({0.0F, 1.2F, -1.9F}), gray, 3.3F, kCasts);
	const uint32_t red = b.Material(Color(200, 90, 60));
	b.Shape(DrawShape::Cube, {0.3F, 1.3F, 0.3F}, Place({-0.7F, 0.65F, 0.0F}), red, 0.7F, kCasts);
	b.Shape(DrawShape::Sphere, glm::vec3(0.35F), Place({0.4F, 0.35F, 0.3F}), red, 0.35F, kCasts);
	b.Shape(DrawShape::Cube, glm::vec3(0.35F), Place({0.7F, 1.4F, -0.7F}), red, 0.35F, kCasts); // in the air
	b.SpotLight({-1.8F, 2.4F, 2.4F}, {0.1F, 0.4F, -0.4F}, Color(255, 225, 180), 9.0F, {.inner = 18.0F, .outer = 28.0F});
	b.Frame().lights.back().casts_shadows = true;
}

// A lamp in the middle of an open-fronted room with something on every side of it: shadows on both walls, the back, the
// ceiling and the floor, the floor before it too, running unbroken from one cube face to the next.
void PointShadow(Builder& b) {
	constexpr uint32_t kCasts = render::draw_flags::kCastsShadow;
	b.Camera({0.37F, 1.93F, 5.6F}, {0.06F, 1.12F, 0.0F}); // off center, so no edge runs along a row of pixels
	// With MSAA a pixel on a crease is shaded at its center, which can lie behind the next wall: adapters differ there.
	b.Frame().settings.msaa_samples = 1;
	b.Sun();
	b.Frame().lights.back().intensity = 0.1F;
	const uint32_t gray = b.Material(Color(200, 200, 200));
	const auto box = [&](const glm::vec3 center, const glm::vec3 size, const uint32_t material) {
		b.Shape(DrawShape::Cube, size, Place(center), material, glm::length(size) * 0.5F, kCasts);
	};
	box({0.0F, -0.05F, 0.8F}, {4.2F, 0.1F, 5.0F}, gray);
	box({0.0F, 2.45F, 0.0F}, {4.2F, 0.1F, 3.4F}, gray);
	// The walls run into each other and into the floor and ceiling: no two of their sides lie in one plane.
	box({-2.05F, 1.2F, 0.0F}, {0.1F, 2.44F, 3.44F}, gray);
	box({2.05F, 1.2F, 0.0F}, {0.1F, 2.44F, 3.44F}, gray);
	box({0.0F, 1.2F, -1.75F}, {4.14F, 2.46F, 0.1F}, gray);
	const uint32_t red = b.Material(Color(200, 90, 60));
	const glm::vec3 lamp{0.0F, 1.2F, 0.0F};
	for (const float side : {-1.0F, 1.0F}) {
		box(lamp + glm::vec3{0.7F * side, 0.0F, 0.0F}, {0.06F, 0.7F, 0.12F}, red);
		box(lamp + glm::vec3{0.0F, 0.6F * side, 0.0F}, {0.7F, 0.06F, 0.12F}, red);
		box(lamp + glm::vec3{0.0F, 0.0F, 0.7F * side}, {0.12F, 0.7F, 0.06F}, red);
		// Toward a corner of the cube, and across an edge.
		box(lamp + glm::vec3{0.45F * side, -0.45F, 0.45F}, glm::vec3(0.12F), red);
		box(lamp + glm::vec3{0.5F * side, 0.5F, -0.2F}, {0.1F, 0.1F, 0.4F}, red);
	}
	b.PointLight(lamp, Color(255, 225, 180), 8.0F);
	b.Frame().lights.back().casts_shadows = true;
}

// Spheres of `color`, rougher from left to right and more metallic from bottom to top.
void SphereGrid(Builder& b, const core::Rgba color) {
	constexpr int kColumns = 5;
	constexpr int kRows = 3;
	constexpr float kSpacing = 0.52F;
	b.Camera({0.0F, 0.0F, 3.2F}, {0.0F, 0.0F, 0.0F});
	for (int row = 0; row < kRows; ++row) {
		for (int column = 0; column < kColumns; ++column) {
			const uint32_t material = b.MaterialOf({
				.fields = {
					.color = color,
					.metallic = static_cast<float>(row) / (kRows - 1),
					.roughness = static_cast<float>(column) / (kColumns - 1),
				},
			});
			const glm::vec3 at{
				(static_cast<float>(column) - (kColumns - 1) / 2.0F) * kSpacing,
				(static_cast<float>(row) - (kRows - 1) / 2.0F) * kSpacing * 1.4F,
				0.0F,
			};
			b.Shape(DrawShape::Sphere, glm::vec3(0.23F), Place(at), material, 0.23F);
		}
	}
}

// The sphere grid under the sun, a point light and the environment.
void PbrSpheres(Builder& b) {
	b.Sun({-0.4F, -0.6F, -1.0F});
	b.PointLight({-1.6F, -0.6F, 1.2F}, Color(90, 150, 255), 6.0F);
	SphereGrid(b, Color(230, 150, 70));
}

// The same grid under a strong gradient alone: the horizon's edge is sharp in a smooth metal and blurs with roughness.
void EnvironmentReflections(Builder& b) {
	b.Sun();
	b.Frame().lights.back().intensity = 0.0F;
	b.Environment({
		.sky = Color(255, 170, 60),
		.horizon = Color(20, 30, 60),
		.ground = Color(60, 200, 255),
		.intensity = 1.0F,
	});
	SphereGrid(b, Color(230, 230, 230));
}

// The same grid lit by the test image alone, whose sun is behind the spheres and whose dark side is behind the camera.
void EnvironmentImage(Builder& b) {
	b.Sun();
	b.Frame().lights.back().intensity = 0.0F;
	b.SkyImage({.intensity = 1.0F});
	SphereGrid(b, Color(230, 230, 230));
}

// Turned half around, so the sun is behind the camera.
void EnvironmentImageRotated(Builder& b) {
	b.Sun();
	b.Frame().lights.back().intensity = 0.0F;
	b.SkyImage({.intensity = 1.0F, .rotation = glm::radians(180.0F)});
	SphereGrid(b, Color(230, 230, 230));
}

// The test image as the sky, its sun in view: behind a cube's edges and a translucent cube.
void SkyBackground(Builder& b) {
	b.ClearColor(Color(255, 0, 255)); // none of it shows
	b.Camera({0.0F, 0.0F, 3.0F}, {1.2F, 0.7F, 0.0F});
	b.Sun();
	b.Frame().lights.back().intensity = 0.0F;
	b.SkyImage({.intensity = 1.0F, .draw_background = true});
	const glm::mat4 tilted =
		glm::rotate(Place({0.6F, 0.4F, 0.0F}), glm::radians(35.0F), glm::normalize(glm::vec3{1.0F, 0.6F, 0.3F}));
	b.Shape(DrawShape::Cube, glm::vec3(0.7F), tilted, b.Material(Color(230, 230, 230)), 0.7F);
	b.Shape(
		DrawShape::Cube,
		glm::vec3(0.7F),
		Place({1.9F, 1.2F, 0.0F}),
		b.Material(Color(255, 255, 255, kSeeThrough)),
		0.7F,
		render::draw_flags::kTranslucent
	);
}

// A dome bulging out of a flat square, as a glTF normal map: green points up the image.
core::Rgba DomeNormal(const int x, const int y) {
	constexpr float kCenter = 15.5F; // of 32 texels
	constexpr float kRadius = 13.0F;
	const glm::vec2 out{(static_cast<float>(x) - kCenter) / kRadius, (kCenter - static_cast<float>(y)) / kRadius};
	const float squared = glm::dot(out, out);
	const glm::vec3 normal = squared < 1.0F ? glm::vec3(out, std::sqrt(1.0F - squared)) : glm::vec3(0.0F, 0.0F, 1.0F);
	const glm::vec3 stored = (normal * 0.5F + 0.5F) * 255.0F + 0.5F;
	return Color(static_cast<uint8_t>(stored.x), static_cast<uint8_t>(stored.y), static_cast<uint8_t>(stored.z));
}

// A square facing +z (or, `back`, -z) with the image across its front, mirrored or not, with tangents or without.
assets::MeshAsset MappedSquare(const bool mirrored, const bool back, const bool tangents) {
	constexpr float kHalf = 0.42F;
	const float right = back ? -1.0F : 1.0F; // world x of the front's right
	assets::MeshAsset mesh;
	for (const glm::vec2 corner : {glm::vec2{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}) {
		mesh.positions.push_back({corner.x * right * kHalf, corner.y * kHalf, 0.0F});
		mesh.normals.push_back({0.0F, 0.0F, right});
		const float u = corner.x * 0.5F + 0.5F;
		mesh.uv0.push_back({mirrored ? 1.0F - u : u, 0.5F - corner.y * 0.5F});
		// glTF's bitangent, cross(normal, tangent) * w, points up the image.
		if (tangents) mesh.tangents.push_back({mirrored ? -right : right, 0.0F, 0.0F, mirrored ? -1.0F : 1.0F});
	}
	mesh.indices = {0, 1, 2, 0, 2, 3};
	return mesh;
}

// One normal map, a dome, lit from the upper left. Top row: meshes with tangents; bottom row: without. From the left:
// plain, its image mirrored, its transform mirrored, and seen from behind, where the dome is a dent. The rows match.
void NormalMapped(Builder& b) {
	b.Camera({0.0F, 0.0F, 3.6F}, {0.0F, 0.0F, 0.0F});
	b.Sun({0.7F, -0.7F, -0.8F});
	const uint32_t material = b.MaterialOf({
		.fields = {.color = Color(200, 200, 205), .double_sided = true},
		.normal_map = b.Image(32, assets::TextureFilter::Linear, DomeNormal),
	});
	constexpr int kColumns = 4;
	for (int i = 0; i < 2 * kColumns; ++i) {
		const int column = i % kColumns;
		const flecs::entity_t mesh = b.ModelMesh(MappedSquare(column == 1, column == 3, i < kColumns));
		const bool flipped = column == 2;
		b.MeshPart(
			mesh,
			0,
			glm::scale(
				Place({-1.41F + 0.94F * static_cast<float>(column), i < kColumns ? 0.6F : -0.6F, 0.0F}),
				{flipped ? -1.0F : 1.0F, 1.0F, 1.0F}
			),
			material,
			render::kNoPartMaterial,
			2000 + i,
			render::kNoExtra,
			render::draw_flags::kDoubleSided
		);
	}
}

// Three spheres of one white metallic, rough material, each with an ORM map of stripes in one channel: occlusion (the
// environment light only), roughness and metalness.
void OrmMapped(Builder& b) {
	b.Camera({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F});
	b.Sun({0.5F, -0.6F, -1.0F});
	b.Environment(render::Environment::Constant(Color(150, 170, 220), 0.8F));
	const std::array<core::Rgba (*)(int, int), 3> stripes = {
		[](const int x, int) { return x % 4 < 2 ? Color(255, 255, 0) : Color(0, 255, 0); },
		[](const int x, int) { return x % 4 < 2 ? Color(255, 200, 255) : Color(255, 90, 255); },
		[](const int x, int) { return x % 4 < 2 ? Color(255, 120, 255) : Color(255, 120, 0); },
	};
	for (size_t i = 0; i < stripes.size(); ++i) {
		const uint32_t material = b.MaterialOf({
			.fields = {.color = Color(235, 180, 120), .metallic = 1.0F, .roughness = 1.0F},
			.orm_map = b.Image(32, assets::TextureFilter::Nearest, stripes[i]),
		});
		const glm::vec3 at{(static_cast<float>(i) - 1.0F) * 0.95F, 0.0F, 0.0F};
		b.Shape(DrawShape::Sphere, glm::vec3(0.44F), Place(at), material, 0.44F);
	}
}

// One emissive map, a checker, on three cubes facing a dim sun: at strength 1, tinted and three times as strong, and on
// an unlit blue one, whose color shows between the glowing cells.
void EmissiveMapped(Builder& b) {
	b.Camera({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F});
	b.Sun({0.0F, 0.0F, -1.0F});
	b.Frame().lights.back().intensity = 0.05F;
	const flecs::entity_t map = b.Image(8, assets::TextureFilter::Nearest, [](const int x, const int y) {
		return (x / 2 + y / 2) % 2 == 0 ? Color(200, 200, 200) : Color(0, 0, 0);
	});
	const core::Rgba white = Color(255, 255, 255);
	const std::array<render::Material, 3> materials = {{
		{.color = Color(120, 120, 120), .emissive = white},
		{.color = Color(120, 120, 120), .emissive = Color(255, 150, 60), .emissive_strength = 3.0F},
		{.color = Color(20, 40, 120), .unlit = true, .emissive = white, .emissive_strength = 0.5F},
	}};
	for (size_t i = 0; i < materials.size(); ++i) {
		const glm::vec3 at{(static_cast<float>(i) - 1.0F) * 0.95F, 0.0F, 0.0F};
		const uint32_t material = b.MaterialOf({.fields = materials[i], .emissive_map = map});
		// Turned a little: an edge along the pixels covers other samples on each adapter.
		const glm::mat4 turned = glm::rotate(Place(at), glm::radians(7.0F), {0.0F, 0.0F, 1.0F});
		b.Shape(DrawShape::Cube, {0.8F, 0.8F, 0.1F}, turned, material, 0.6F);
	}
}

// emissive_map with bloom, which that golden shows without.
void Glow(Builder& b) {
	EmissiveMapped(b);
	b.Frame().post_process.bloom = 0.2F;
}

// A white sphere and a tilted cube lit by a strong gradient alone: blue from above, orange from below.
void EnvironmentGradient(Builder& b) {
	b.Camera({0.0F, 0.0F, 3.0F}, {0.0F, 0.0F, 0.0F});
	b.Sun();
	b.Frame().lights.back().intensity = 0.0F;
	b.Environment({
		.sky = Color(90, 160, 255),
		.horizon = Color(60, 60, 60),
		.ground = Color(255, 130, 40),
		.intensity = 1.0F,
	});
	const uint32_t white = b.MaterialOf({.fields = {.color = Color(255, 255, 255)}});
	b.Shape(DrawShape::Sphere, glm::vec3(0.6F), Place({-0.7F, 0.0F, 0.0F}), white, 0.6F);
	const glm::mat4 tilted =
		glm::rotate(Place({0.75F, 0.0F, 0.0F}), glm::radians(35.0F), glm::normalize(glm::vec3{1.0F, 0.6F, 0.3F}));
	b.Shape(DrawShape::Cube, glm::vec3(0.8F), tilted, white, 0.7F);
}

// Each golden's builder, by name.
struct GoldenEntry {
	std::string_view name;
	void (*build)(Builder&);
	bool per_adapter{false};
};
constexpr std::array<GoldenEntry, 28> kGoldens = {{
	{"rough", Rough},
	{"depth_msaa_edges", DepthMsaaEdges},
	{"texture_filtering", TextureFiltering},
	{"derivatives_normals", DerivativesNormals},
	{"translucent_order", TranslucentOrder},
	// Which pixels a 1-pixel line covers isn't pinned down by WebGPU: the measurement (README.md) found SwiftShader's
	// lines a pixel over from WARP's, so lines keep a golden per adapter.
	{"lines", Lines, true},
	{"mesh_overrides", MeshOverrides},
	{"skinned_bend", SkinnedBend},
	{"sun_shadows", SunShadows},
	{"spot_shadow", SpotShadow},
	{"point_shadow", PointShadow},
	{"shadow_pcf_edge", ShadowPcfEdge},
	{"shadow_cascade_band", ShadowCascadeBand},
	{"bright_edge", BrightEdge},
	{"false_color", FalseColor},
	{"pbr_spheres", PbrSpheres},
	{"spot_cones", SpotCones},
	{"normal_map", NormalMapped},
	{"orm_map", OrmMapped},
	{"emissive_map", EmissiveMapped},
	{"bloom", Glow},
	{"environment_gradient", EnvironmentGradient},
	{"environment_reflections", EnvironmentReflections},
	{"environment_image", EnvironmentImage},
	{"environment_image_rotated", EnvironmentImageRotated},
	{"sky_background", SkyBackground},
	{"canvas2d", Canvas2D},
	{"text", Text},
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
