// The Canvas's letterbox (render phase 2, #149 section 8): where the Canvas lands in the window's real pixels, and the
// one scale and offset that map Canvas units to window pixels and back. Pure CPU: no GPU.

#include <gtest/gtest.h>

#include "engine/render/canvas_viewport.hpp"

using engine::render::CanvasViewport;
using engine::render::FitCanvasViewport;

namespace {

constexpr glm::ivec2 kCanvas{1280, 720};

TEST(CanvasViewport, AWindowOfTheCanvasSizeShowsItOneToOne) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 1280, 720);

	EXPECT_EQ(viewport.x, 0);
	EXPECT_EQ(viewport.y, 0);
	EXPECT_EQ(viewport.width, 1280);
	EXPECT_EQ(viewport.height, 720);
	EXPECT_FLOAT_EQ(viewport.scale, 1.0F);
}

// A high-density display (a device pixel ratio of 2 on the web) has twice the pixels: the Canvas draws at all of them.
TEST(CanvasViewport, ADoubleDensityWindowDrawsTheCanvasAtTwiceItsUnits) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 2560, 1440);

	EXPECT_EQ(viewport.width, 2560);
	EXPECT_EQ(viewport.height, 1440);
	EXPECT_FLOAT_EQ(viewport.scale, 2.0F);
}

TEST(CanvasViewport, AWideWindowPutsBarsLeftAndRight) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 2000, 900); // 1.25x, limited by the height

	EXPECT_EQ(viewport.x, 200);
	EXPECT_EQ(viewport.y, 0);
	EXPECT_EQ(viewport.width, 1600);
	EXPECT_EQ(viewport.height, 900);
	EXPECT_FLOAT_EQ(viewport.scale, 1.25F);
}

TEST(CanvasViewport, ATallWindowPutsBarsAboveAndBelow) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 1280, 1024);

	EXPECT_EQ(viewport.x, 0);
	EXPECT_EQ(viewport.y, 152);
	EXPECT_EQ(viewport.width, 1280);
	EXPECT_EQ(viewport.height, 720);
}

// The viewport is whole pixels, so the 3D targets have a whole size; the scale follows the rounded width.
TEST(CanvasViewport, AnOddWindowGetsAWholePixelViewport) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 1001, 720); // 0.78203x

	EXPECT_EQ(viewport.width, 1001);
	EXPECT_EQ(viewport.height, 563); // 563.06
	EXPECT_EQ(viewport.y, 78);       // (720 - 563) / 2, rounded down
	EXPECT_FLOAT_EQ(viewport.scale, 1001.0F / 1280.0F);
}

TEST(CanvasViewport, CanvasUnitsMapToWindowPixelsThroughTheScaleAndOffset) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 2000, 900);

	EXPECT_EQ(viewport.ToWindow({0.0F, 0.0F}), glm::vec2(200.0F, 0.0F));
	EXPECT_EQ(viewport.ToWindow({1280.0F, 720.0F}), glm::vec2(1800.0F, 900.0F));
	EXPECT_EQ(viewport.ToWindow({100.0F, 40.0F}), glm::vec2(325.0F, 50.0F));
}

TEST(CanvasViewport, WindowPixelsMapBackToCanvasUnits) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 2000, 900);

	EXPECT_EQ(viewport.ToCanvas({325.0F, 50.0F}), glm::vec2(100.0F, 40.0F));
	EXPECT_EQ(viewport.ToCanvas(viewport.ToWindow({640.0F, 360.0F})), glm::vec2(640.0F, 360.0F));
}

TEST(CanvasViewport, AWindowPointOnABarLandsOutsideTheCanvas) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 2000, 900);

	EXPECT_LT(viewport.ToCanvas({100.0F, 450.0F}).x, 0.0F);
	EXPECT_GT(viewport.ToCanvas({1900.0F, 450.0F}).x, 1280.0F);
}

TEST(CanvasViewport, ACanvasRectMapsToWindowPixels) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 2000, 900);

	const engine::core::Rect rect =
		viewport.RectToWindow(engine::core::Rect{.x = 100.0F, .y = 40.0F, .w = 80.0F, .h = 8.0F});

	EXPECT_FLOAT_EQ(rect.x, 325.0F);
	EXPECT_FLOAT_EQ(rect.y, 50.0F);
	EXPECT_FLOAT_EQ(rect.w, 100.0F);
	EXPECT_FLOAT_EQ(rect.h, 10.0F);
}

// A minimized window has no pixels: the viewport is empty, and mapping through it never divides by zero.
TEST(CanvasViewport, AWindowWithNoSizeHasAnEmptyViewport) {
	const CanvasViewport viewport = FitCanvasViewport(kCanvas, 0, 0);

	EXPECT_EQ(viewport.width, 0);
	EXPECT_EQ(viewport.height, 0);
	EXPECT_FLOAT_EQ(viewport.scale, 1.0F);
	EXPECT_EQ(viewport.ToCanvas({10.0F, 20.0F}), glm::vec2(10.0F, 20.0F));
}

} // namespace
