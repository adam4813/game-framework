// The depth prepass (RenderSettings::depth_prepass) changes how a Frame is drawn, never what it shows: every Frame here
// is drawn with and without it, and not one pixel may differ. No golden is involved, so these run on every adapter.
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include <glm/gtc/matrix_transform.hpp>
#include <gtest/gtest.h>

#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "golden_frames.hpp"
#include "harness.hpp"
#include "temp_directory.hpp"

namespace render_images { namespace {

using engine::render::DrawShape;
using engine::render::RenderFrame;

// Draws Frames of one size, on one Renderer.
class Canvas {
public:
	Canvas(const uint32_t width, const uint32_t height) :
			surface_(engine::gfx::Surface::Offscreen(SharedGpu()->gpu, width, height)) {}

	Image Draw(const RenderFrame& frame) {
		const int errors_before = ErrorCount();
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

// Expects `frame` to look the same with the prepass, at both sample counts, and leaves it on.
void ExpectSamePicture(Canvas& canvas, RenderFrame& frame, const std::string& name) {
	for (const uint32_t samples : {4U, 1U}) {
		SCOPED_TRACE(samples);
		frame.settings.msaa_samples = samples;
		frame.settings.depth_prepass = false;
		const Image without = canvas.Draw(frame);
		frame.settings.depth_prepass = true;
		const Image with = canvas.Draw(frame);
		ASSERT_FALSE(without.rgba.empty());
		const Comparison comparison = Compare(with, without, {.channel = 0, .share = 0.0});
		EXPECT_EQ(comparison.over, 0) << "max channel difference " << comparison.max_channel;
		if (comparison.over > 0) {
			KeepActual("prepass_" + name, with);
			ReportMismatch("prepass_" + name, with, &without, comparison);
		}
	}
}

class DepthPrepass : public testing::TestWithParam<std::string_view> {};

TEST_P(DepthPrepass, DrawsTheSamePicture) {
	ASSERT_NE(SharedGpu(), nullptr);
	const auto golden = MakeGoldenFrame(GetParam());
	ASSERT_NE(golden, nullptr);
	Canvas canvas(golden->width, golden->height);
	ExpectSamePicture(canvas, golden->frame, golden->name);
}

INSTANTIATE_TEST_SUITE_P(
	Frames,
	DepthPrepass,
	testing::ValuesIn(GoldenNames()),
	[](const testing::TestParamInfo<std::string_view>& info) { return std::string(info.param); }
);

// Waves that move every vertex by a sum no two compilers need round alike, and holes whose edge is a steep slope of
// coverage, some of it only in the unlit variant.
constexpr auto kWavingShader = R"(
fn vertex_offset(in: VertexIn) -> vec3f {
	let phase = dot(in.position, vec3f(7.3, 3.1, 5.7));
	return in.normal * sin(phase) * 0.137 + vec3f(cos(phase * 1.7), sin(phase * 2.3), cos(phase * 0.9)) * 0.071;
}
fn surface(in: SurfaceIn) -> SurfaceOut {
	var out = standard_surface(in);
	var wave = sin(in.position.x * 31.0) * sin(in.position.y * 29.0 + in.position.z * 17.0);
	if (UNLIT) {
		wave += 0.2;
	}
	out.coverage = 0.5 + 0.5 * wave;
	return out;
}
)";

// Crossing shapes, tilted and near the camera, each with and without holes, lit and unlit, that its shader moves.
TEST(DepthPrepass, KeepsWhatAVertexOffsetMovesAndACutoutCuts) {
	ASSERT_NE(SharedGpu(), nullptr);
	const test_support::TempDirectory dir("depth_prepass_shader");
	dir.Write("waving.wgsl", kWavingShader);
	const std::string path = (dir.Path() / "waving.wgsl").generic_string();
	const engine::assets::SurfaceInterface interface{.entry = {.path = "waving.wgsl"}, .version = 1};
	constexpr flecs::entity_t kShader = 700;

	constexpr int kWidth = 320;
	constexpr int kHeight = 240;
	RenderFrame frame;
	frame.settings.canvas = {kWidth, kHeight};
	frame.assets.push_back(
		{.id = kShader, .kind = engine::assets::AssetType::Shader, .version = 1, .data = &interface, .path = &path}
	);
	const glm::vec3 eye{103.1F, 2.3F, -57.9F}; // far from the origin, where floats are coarser
	frame.views.push_back({
		.id = 1,
		.view = glm::lookAt(eye, eye + glm::vec3{0.1F, -0.3F, -1.0F}, {0.0F, 1.0F, 0.0F}),
		.proj = glm::perspective(
			glm::radians(60.0F),
			static_cast<float>(kWidth) / kHeight,
			engine::render::kClipNear,
			engine::render::kClipFar
		),
		.viewport = {0, 0, kWidth, kHeight},
	});
	for (uint32_t i = 0; i < 4; ++i) {
		frame.materials.push_back({
			.fields =
				{
					.color = {static_cast<uint8_t>(60 + i * 60), 200, static_cast<uint8_t>(240 - i * 50), 255},
					.unlit = i % 2 == 1,
					.alpha_cutoff = i >= 2 ? 0.5F : 0.0F,
				},
			.surface_shader = kShader,
		});
	}
	constexpr std::array kShapes{DrawShape::Sphere, DrawShape::Cube, DrawShape::Capsule};
	for (int i = 0; i < 36; ++i) {
		const glm::vec3 center =
			eye + glm::vec3{(i % 6 - 2.5F) * 0.8F, (i / 6 - 3.0F) * 0.7F, -3.0F - static_cast<float>(i % 5) * 0.4F};
		const auto turn = static_cast<float>(i);
		frame.draws.push_back({
			.shape = kShapes[static_cast<size_t>(i) % kShapes.size()],
			.shape_size = glm::vec3{0.6F},
			.material = static_cast<uint32_t>(i) % 4,
			.transform = glm::rotate(glm::translate(glm::mat4{1.0F}, center), turn, glm::vec3{0.3F, 0.8F, 0.5F}),
			.bounds = {.center = center, .radius = 2.0F},
		});
	}

	Canvas canvas(kWidth, kHeight);
	ExpectSamePicture(canvas, frame, "vertex_offset");
	EXPECT_GT(LitShare(canvas.Draw(frame), 100), 0.3) << "the shapes fill the view";
	EXPECT_EQ(canvas.Stats().draws_skipped, 0);
}

// Off, it draws nothing of its own and isn't timed; on, each opaque draw is drawn twice.
TEST(DepthPrepass, CostsNothingWhenOff) {
	ASSERT_NE(SharedGpu(), nullptr);
	const auto golden = MakeGoldenFrame("depth_msaa_edges");
	ASSERT_NE(golden, nullptr);
	RenderFrame& frame = golden->frame;
	Canvas canvas(golden->width, golden->height);
	// The draw calls, and whether the newest Frame timed has the row.
	const auto draw = [&](const bool prepass) {
		frame.settings.depth_prepass = prepass;
		bool timed = false;
		for (int i = 0; i < 20; ++i) { // a Frame's times come back up to 3 Frames later, or never
			canvas.Draw(frame);
			const auto& passes = canvas.Stats().gpu_passes;
			if (passes.empty()) continue;
			timed = std::ranges::contains(passes, "depth prepass", &engine::render::GpuPassTime::pass);
		}
		return std::pair{canvas.Stats().draw_calls, timed};
	};
	const auto [draws, off_timed] = draw(false);
	EXPECT_FALSE(off_timed);
	const auto [more_draws, on_timed] = draw(true);
	EXPECT_EQ(more_draws, draws * 2);
	EXPECT_EQ(on_timed, canvas.Stats().gpu_timing != engine::render::GpuTiming::NotSupported);
	EXPECT_EQ(draw(false), (std::pair{draws, false}));
}

}} // namespace render_images
