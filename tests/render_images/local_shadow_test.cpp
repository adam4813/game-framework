// The point and spot lights' shadow maps, read back from rendered images: shadows where they belong, none where they don't.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "harness.hpp"

namespace render_images { namespace {

using engine::render::DrawShape;
using engine::render::LightKind;
using engine::render::RenderFrame;
using engine::render::RenderLight;
using engine::render::WebGpuRenderer;

constexpr int kSide = 256;

// Straight down on a floor at y = 0 that casts too, `width` meters across the view, lit by nothing yet.
RenderFrame FloorFrame(const float width) {
	RenderFrame frame;
	frame.post_process.bloom = 0.0F;
	frame.environment.intensity = 0.0F;
	frame.settings.canvas = {kSide, kSide};
	frame.settings.msaa_samples = 1;
	frame.settings.shadow_atlas_size = 1024;
	const float half = width * 0.5F;
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(glm::vec3{0.0F, 50.0F, 0.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 0.0F, -1.0F}),
		.proj = glm::ortho(-half, half, -half, half, engine::render::kClipNear, engine::render::kClipFar),
		.projection = engine::render::Projection::Orthographic,
		.viewport = {0, 0, kSide, kSide},
	});
	// Black: without one there's a default sun.
	frame.lights.push_back({.kind = LightKind::Directional, .id = 1, .direction = {0, -1, 0}, .intensity = 0.0F});
	frame.materials = {{.fields = {.color = {200, 200, 200, 255}}}};
	frame.draws.push_back({
		.shape = DrawShape::Cube,
		.shape_size = {60.0F, 1.0F, 60.0F},
		.transform = glm::translate(glm::mat4{1.0F}, {0.0F, -0.5F, 0.0F}),
		.bounds = {.radius = 45.0F},
		.flags = engine::render::draw_flags::kCastsShadow,
	});
	return frame;
}

void AddBox(RenderFrame& frame, const glm::vec3 center, const glm::vec3 size) {
	frame.draws.push_back({
		.shape = DrawShape::Cube,
		.shape_size = size,
		.transform = glm::translate(glm::mat4{1.0F}, center),
		.bounds = {.center = center, .radius = glm::length(size) * 0.5F},
		.flags = engine::render::draw_flags::kCastsShadow,
	});
}

RenderLight
Spot(const flecs::entity_t id, const glm::vec3 position, const glm::vec3 target, const float outer, const float range) {
	return {
		.kind = LightKind::Spot,
		.id = id,
		.position = position,
		.direction = glm::normalize(target - position),
		.color = {255, 255, 255, 255},
		.intensity = 1.0F,
		.range = range,
		.attenuation = {1.0F, 0.0F, 0.0F},
		.cone = {.inner = outer * 0.9F, .outer = outer},
		.casts_shadows = true,
	};
}

class LocalShadowImages : public testing::Test {
protected:
	void SetUp() override {
		gpu_ = SharedGpu();
		ASSERT_NE(gpu_, nullptr);
		errors_ = ErrorCount();
		surface_ = std::make_unique<engine::gfx::Surface>(engine::gfx::Surface::Offscreen(gpu_->gpu, kSide, kSide));
		Restart();
	}
	void TearDown() override { EXPECT_EQ(ErrorCount(), errors_) << "WebGPU errors while drawing (see the log)"; }

	// A new Renderer, which remembers nothing of earlier Frames.
	void Restart() { renderer_ = std::make_unique<WebGpuRenderer>(gpu_->gpu, *surface_, GetOptions().assets); }

	// The red channel of the Frame drawn, row by row.
	std::vector<int> Draw(const RenderFrame& frame) {
		const auto image =
			DrawUntilComplete(gpu_->gpu, *surface_, *renderer_, [&]() -> const RenderFrame& { return frame; });
		EXPECT_TRUE(image) << image.error();
		std::vector<int> red;
		for (size_t i = 0; image && i < image->rgba.size(); i += 4) {
			red.push_back(image->rgba[i]);
		}
		red.resize(size_t{kSide} * kSide);
		return red;
	}

	const TestGpu* gpu_{nullptr};
	int errors_{0};
	std::unique_ptr<engine::gfx::Surface> surface_;
	std::unique_ptr<WebGpuRenderer> renderer_;
};

int LargestDifference(const std::vector<int>& a, const std::vector<int>& b) {
	int largest = 0;
	for (size_t i = 0; i < a.size(); ++i) {
		largest = std::max(largest, std::abs(a[i] - b[i]));
	}
	return largest;
}

// Leaves the floor's light the smallest tile a spot light can have: the second band's in the smallest atlas, 128 texels.
void FillTheFirstBand(RenderFrame& frame) {
	for (uint32_t i = 0; i < 6; ++i) {
		// Brighter for the ranking, but shining away from the floor.
		RenderLight light = Spot(100 + i, {0.0F, 3.0F, 0.0F}, {0.0F, 4.0F, 0.0F}, 20.0F, 1.0F);
		light.intensity = 1000.0F;
		frame.lights.push_back(light);
	}
}

struct Aim {
	const char* name;
	glm::vec3 position;
	glm::vec3 target;
	float outer;
	float range;
};
constexpr std::array kAims{
	Aim{"straight down", {0.0F, 3.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, 30.0F, 10.0F},
	Aim{"grazing", {-6.0F, 0.6F, 0.0F}, {4.0F, 0.0F, 0.0F}, 25.0F, 20.0F},
	Aim{"80 degrees, down", {0.0F, 1.5F, 0.0F}, {0.0F, 0.0F, 0.0F}, 80.0F, 12.0F},
	Aim{"80 degrees, sideways", {-6.0F, 1.5F, 0.0F}, {0.0F, 1.0F, 1.0F}, 80.0F, 20.0F},
};

TEST_F(LocalShadowImages, AFloorNeverShadowsItself) {
	for (const Aim& aim : kAims) {
		for (const bool small_tile : {false, true}) {
			SCOPED_TRACE(std::string(aim.name) + (small_tile ? ", small tile" : ""));
			RenderFrame frame = FloorFrame(16.0F);
			frame.lights.push_back(Spot(2, aim.position, aim.target, aim.outer, aim.range));
			if (small_tile) FillTheFirstBand(frame);
			const auto shadowed = Draw(frame);
			EXPECT_EQ(renderer_->Stats().shadow_views, small_tile ? 7 : 1);
			frame.lights[1].casts_shadows = false;
			const auto open = Draw(frame);
			EXPECT_GT(*std::ranges::max_element(open), 50);
			EXPECT_LE(LargestDifference(shadowed, open), 1);
		}
	}
}

// A block on the floor: the floor behind it is dark right from its foot, and the floor before it stays lit.
TEST_F(LocalShadowImages, AShadowStartsAtItsCastersFoot) {
	for (const Aim& aim : {kAims[1], kAims[3]}) {
		for (const bool small_tile : {false, true}) {
			SCOPED_TRACE(std::string(aim.name) + (small_tile ? ", small tile" : ""));
			RenderFrame frame = FloorFrame(16.0F);
			frame.lights.push_back(Spot(2, aim.position, aim.target, aim.outer, aim.range));
			// At 80 degrees a texel of the small tile is 0.4 m there: a lookup moves up as far as a low block is high.
			const bool coarse = small_tile && aim.outer > 45.0F;
			const float height = coarse ? 2.0F : 1.0F;
			AddBox(frame, {-2.0F, height * 0.5F, 0.0F}, {0.5F, height, 2.0F});
			if (small_tile) FillTheFirstBand(frame);
			const auto shadowed = Draw(frame);
			frame.lights[1].casts_shadows = false;
			const auto open = Draw(frame);
			const auto at = [](const std::vector<int>& image, const float x) {
				const int column = static_cast<int>((x / 16.0F + 0.5F) * kSide);
				return image[static_cast<size_t>(kSide / 2 * kSide + column)];
			};
			const float gap = coarse ? 0.6F : 0.15F; // from the block's side, at x = -1.75
			EXPECT_LT(at(shadowed, -1.75F + gap) * 4, at(open, -1.75F + gap));
			EXPECT_EQ(at(shadowed, -3.0F), at(open, -3.0F));
		}
	}
}

// Five lights in a row, all but the middle one with a plate right under it that fills its map: nothing of the plates
// shows in the middle light, whose tile lies among theirs.
TEST_F(LocalShadowImages, ATilesNeighborsNeverBleedIntoIt) {
	constexpr float kWidth = 3.0F; // of the view: a pixel is about a texel of the map
	RenderFrame frame = FloorFrame(kWidth);
	for (int i = 0; i < 5; ++i) {
		const float x = static_cast<float>(i) * 3.0F - 6.0F;
		// An edge as hard and wide as the map holds.
		RenderLight light = Spot(2 + static_cast<uint32_t>(i), {x, 2.0F, 0.0F}, {x, 0.0F, 0.0F}, 35.0F, 8.0F);
		light.cone.inner = light.cone.outer;
		frame.lights.push_back(light);
		if (i != 2) AddBox(frame, {x, 1.7F, 5.0F}, {2.0F, 0.02F, 2.0F});
	}
	for (int turn = 0; turn < 2; ++turn) {
		const auto clear = Draw(frame);
		RenderFrame blocked = frame;
		for (size_t i = 1; i < blocked.draws.size(); ++i) {
			blocked.draws[i].transform = glm::translate(blocked.draws[i].transform, {0.0F, 0.0F, -5.0F});
			blocked.draws[i].bounds.center.z -= 5.0F;
		}
		const auto image = Draw(blocked);
		int lit = 0;
		for (int y = 0; y < kSide; ++y) {
			for (int x = 0; x < kSide; ++x) {
				// The middle light's own circle, 1.4 m around x = 0; the plates end at x = +-2.
				const glm::vec2 at = (glm::vec2(x, y) + 0.5F) * (kWidth / kSide) - kWidth * 0.5F;
				if (glm::length(at) > 1.395F) continue;
				const auto pixel = static_cast<size_t>(y * kSide + x);
				EXPECT_NEAR(image[pixel], clear[pixel], 1) << x << ", " << y;
				lit += image[pixel] > 50 ? 1 : 0;
			}
		}
		EXPECT_GT(lit, 1000);
		// Another tile for the middle light: everything moves round the atlas.
		std::rotate(frame.lights.begin() + 1, frame.lights.begin() + 3, frame.lights.end());
		frame.settings.shadow_atlas_size = 2048;
	}
}

// Each Frame draws as a Renderer that saw none before it does.
TEST_F(LocalShadowImages, LightsThatGoStopCastingOrFallOutOfTheBudgetLeaveNothingBehind) {
	RenderFrame frame = FloorFrame(12.0F);
	for (int i = 0; i < 3; ++i) {
		const float x = static_cast<float>(i) * 3.5F - 3.5F;
		frame.lights.push_back(Spot(2 + static_cast<uint32_t>(i), {x, 3.0F, 1.0F}, {x, 0.0F, 0.0F}, 28.0F, 8.0F));
		AddBox(frame, {x, 0.4F, 0.0F}, glm::vec3{0.6F});
	}
	std::vector<RenderFrame> frames{frame};
	frames.push_back(frame);
	frames.back().lights.erase(frames.back().lights.begin() + 1); // the first is gone
	frames.push_back(frame);
	frames.back().lights[2].casts_shadows = false;
	frames.push_back(frame);
	frames.back().settings.max_shadowed_lights = 1;
	frames.push_back(frame);
	frames.back().settings.max_shadowed_lights = 0;
	const std::vector expected{3, 2, 2, 1, 0};

	std::vector<std::vector<int>> kept;
	for (size_t i = 0; i < frames.size(); ++i) {
		kept.push_back(Draw(frames[i]));
		EXPECT_EQ(renderer_->Stats().shadow_views, expected[i]);
	}
	for (size_t i = 0; i < frames.size(); ++i) {
		Restart();
		EXPECT_EQ(LargestDifference(Draw(frames[i]), kept[i]), 0) << "Frame " << i;
	}
	EXPECT_GT(LargestDifference(kept[0], kept[4]), 50) << "the shadows show";
}

// A point light over a plane 1 m away, which sees the cube corners on that side of the light, at (+-1, +-1), the four
// edges between the face toward it and the others, |x| or |z| = 1, and those between the others, |x| = |z| beyond. Seen
// from both sides of the light that is all 12 edges and 8 corners. Small plates half way there throw a checkerboard
// over every one of them.
class PointShadows : public LocalShadowImages, public testing::WithParamInterface<bool> {
protected:
	static constexpr float kWidth = 5.0F; // of the view

	// `up` puts the plane above the light and the camera below them.
	static RenderFrame Scene(const bool up, const bool small_tile) {
		RenderFrame frame = FloorFrame(kWidth);
		RenderLight light = Spot(2, {0.0F, 1.0F, 0.0F}, {0.0F, 0.0F, 0.0F}, 30.0F, 12.0F);
		light.kind = LightKind::Point;
		frame.lights.push_back(light);
		if (up) {
			frame.lights.back().position.y = -1.0F;
			frame.draws[0].transform = glm::translate(glm::mat4{1.0F}, {0.0F, 0.5F, 0.0F});
			frame.views[0].view =
				glm::lookAt(glm::vec3{0.0F, -50.0F, 0.0F}, glm::vec3{0.0F}, glm::vec3{0.0F, 0.0F, -1.0F});
		}
		frame.settings.shadow_atlas_size = small_tile ? 1024 : 4096;
		if (small_tile) { // four brighter ones, inside the plane's slab, take the first two bands: 64 texels are left
			for (uint32_t i = 0; i < 4; ++i) {
				RenderLight other = light;
				other.id = 100 + i;
				other.position = {0.0F, up ? 0.5F : -0.5F, 0.0F};
				other.range = 0.1F;
				other.intensity = 1.0e6F;
				frame.lights.push_back(other);
			}
		}
		return frame;
	}

	// Where pixel (x, y) is on the plane.
	static glm::vec2 OnPlane(const bool up, const int x, const int y) {
		const glm::vec2 at = (glm::vec2(x, y) + 0.5F) * (kWidth / kSide) - kWidth * 0.5F;
		return {up ? -at.x : at.x, at.y};
	}
};

// Lit all over and dark all over: neither a stripe of shadow nor a leak of light along an edge or at a corner. The plane
// is tilted too, since on some slopes the normal offset moves a lookup out of the face it was picked for.
TEST_P(PointShadows, NoSeamShowsInTheOpenOrInTheDark) {
	for (const bool up : {false, true}) {
		for (const glm::vec3 axis : {glm::vec3{0.0F}, {1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {1, 0, 1}}) {
			SCOPED_TRACE(
				testing::Message()
				<< (up ? "plane above" : "plane below")
				<< ", tilted about "
				<< axis.x
				<< ", "
				<< axis.z
			);
			RenderFrame frame = Scene(up, GetParam());
			if (axis != glm::vec3{0.0F}) {
				const glm::mat4 tilt = glm::rotate(glm::mat4{1.0F}, glm::radians(30.0F), glm::normalize(axis));
				frame.draws[0].transform = tilt * frame.draws[0].transform;
				for (size_t i = 2; i < frame.lights.size(); ++i) {
					frame.lights[i].position = tilt * glm::vec4(frame.lights[i].position, 1.0F);
				}
			}
			const auto shadowed = Draw(frame);
			EXPECT_EQ(renderer_->Stats().shadow_views, GetParam() ? 30 : 6);
			frame.lights[1].casts_shadows = false;
			const auto open = Draw(frame);
			EXPECT_GT(*std::ranges::max_element(open), 100);
			// A slope along both of a map's axes darkens by a hair: the bias is sized for a slope along one.
			EXPECT_LE(LargestDifference(shadowed, open), axis.x != 0.0F && axis.z != 0.0F ? 2 : 1);

			// Shut in a box, it lights nothing outside.
			frame.lights[1].casts_shadows = true;
			AddBox(frame, frame.lights[1].position, glm::vec3{0.3F});
			frame.draws.back().flags |= engine::render::draw_flags::kDoubleSided;
			const auto dark = Draw(frame);
			EXPECT_EQ(*std::ranges::max_element(dark), 0);
		}
	}
}

TEST_P(PointShadows, ShadowsRunStraightAcrossEveryEdgeAndCorner) {
	// Texels a pixel has to be from a shadow's outline to be sure of: the filter's 3 and the normal offset's 1.75, more on a
	// slant.
	constexpr float kMargin = 8.0F;
	const float texel = 2.0F * (GetParam() ? 64.0F / 52.0F / 64.0F : 1024.0F / 1012.0F / 1024.0F); // at 1 m
	for (const bool up : {false, true}) {
		SCOPED_TRACE(up ? "plane above" : "plane below");
		RenderFrame frame = Scene(up, GetParam());
		// Cells of 1 m around whole numbers, so every edge and corner runs through the middle of some.
		constexpr int kCells = 3; // to each side of the middle one
		const auto dark_cell = [](const int column, const int row) { return (column + row) % 2 == 0; };
		for (int row = -kCells; row <= kCells; ++row) {
			for (int column = -kCells; column <= kCells; ++column) {
				if (!dark_cell(column, row)) continue;
				const glm::vec2 center = glm::vec2(column, row) * 0.5F;
				AddBox(frame, {center.x, up ? -0.5F : 0.5F, center.y}, {0.5F, 0.002F, 0.5F});
			}
		}
		frame.views[0].view = up ? glm::lookAt(glm::vec3{0, -0.4F, 0}, glm::vec3{0}, glm::vec3{0, 0, -1})
								 : glm::lookAt(glm::vec3{0, 0.4F, 0}, glm::vec3{0}, glm::vec3{0, 0, -1});
		const auto image = Draw(frame);
		frame.lights[1].casts_shadows = false;
		const auto open = Draw(frame);
		std::array<int, 3> checked{}; // near the inner edges, the outer ones, the corners
		for (int y = 0; y < kSide; ++y) {
			for (int x = 0; x < kSide; ++x) {
				const glm::vec2 at = OnPlane(up, x, y);
				const glm::vec2 cell = glm::round(at);
				const glm::vec2 to_outline = 0.5F - glm::abs(at - cell);
				// A texel's side on the plane: it grows with the distance along the face's axis, and a side face sees the
				// plane at a slant.
				const float ahead = std::max({1.0F, std::abs(at.x), std::abs(at.y)});
				const float margin = kMargin * texel * ahead * ahead;
				if (std::min(to_outline.x, to_outline.y) < margin) continue;
				const auto pixel = static_cast<size_t>(y * kSide + x);
				const bool dark = dark_cell(static_cast<int>(cell.x), static_cast<int>(cell.y));
				ASSERT_NEAR(image[pixel], dark ? 0 : open[pixel], 1) << at.x << ", " << at.y;
				const glm::vec2 off = glm::abs(glm::abs(at) - 1.0F);
				const float near = 0.1F;
				if (std::min(off.x, off.y) < near && ahead < 1.0F + near) ++checked[0];
				if (std::abs(std::abs(at.x) - std::abs(at.y)) < near && ahead > 1.0F) ++checked[1];
				if (std::max(off.x, off.y) < near) ++checked[2];
			}
		}
		for (const int count : checked) {
			EXPECT_GT(count, 20);
		}
	}
}

INSTANTIATE_TEST_SUITE_P(Tiles, PointShadows, testing::Bool(), [](const auto& tile) {
	return tile.param ? "Smallest" : "Largest";
});

}} // namespace render_images
