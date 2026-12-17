// The 2D batcher (render phase 2, #149 section 8): the Frame's UIDrawList commands, in Canvas units, become one stream
// of window-pixel quad instances for the SDF pipeline, cut into batches only where the texture or the clip changes.
// Pure CPU: no GPU.

#include <vector>

#include <gtest/gtest.h>

#include "engine/render/canvas_batch.hpp"

using engine::core::Rgba;
using engine::render::CanvasDraws;
using engine::render::CanvasShape;
using engine::render::CanvasViewport;
using engine::render::FitCanvasViewport;
using engine::render::ScissorRect;
using engine::ui::UIDrawList;

namespace {

constexpr Rgba kWhite{.r = 255, .g = 255, .b = 255, .a = 255};
constexpr uint64_t kIcons = 501;
constexpr uint64_t kPanel = 502;

// A 1280 x 720 Canvas in a 2000 x 900 window: 1.25x, bars 200 pixels wide left and right.
const CanvasViewport kViewport = FitCanvasViewport({1280, 720}, 2000, 900);
constexpr ScissorRect kWholeCanvas{.x = 200, .y = 0, .width = 1600, .height = 900};

CanvasDraws Build(const UIDrawList& list, const CanvasViewport& viewport = kViewport) {
	CanvasDraws draws;
	BuildCanvasDraws(list.commands, viewport, draws);
	return draws;
}

TEST(CanvasBatch, ShapesWithNoClipDrawAsOneBatchCutToTheCanvas) {
	UIDrawList list;
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushCircle({50, 50}, 8, kWhite);
	list.PushLine({0, 0}, {20, 20}, 2, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.batches.size(), 1U);
	EXPECT_EQ(draws.batches[0].first, 0U);
	EXPECT_EQ(draws.batches[0].count, 3U);
	EXPECT_EQ(draws.batches[0].scissor, kWholeCanvas); // nothing 2D draws on the bars
	EXPECT_EQ(draws.instances.size(), 3U);
}

TEST(CanvasBatch, AnEmptyListHasNoBatch) {
	const CanvasDraws draws = Build(UIDrawList{});

	EXPECT_TRUE(draws.batches.empty());
	EXPECT_TRUE(draws.instances.empty());
}

// A shape samples no texture, so it rides along in whatever batch is open.
TEST(CanvasBatch, ATexturedRectJoinsTheShapesAroundIt) {
	UIDrawList list;
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushTexturedRect(kIcons, {.x = 0, .y = 0, .w = 16, .h = 16}, kWhite);
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushTexturedRect(kIcons, {.x = 20, .y = 0, .w = 16, .h = 16}, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.batches.size(), 1U);
	EXPECT_EQ(draws.batches[0].texture, kIcons);
	EXPECT_EQ(draws.batches[0].count, 4U);
}

TEST(CanvasBatch, ADifferentTextureStartsANewBatch) {
	UIDrawList list;
	list.PushTexturedRect(kIcons, {.x = 0, .y = 0, .w = 16, .h = 16}, kWhite);
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushTexturedRect(kPanel, {.x = 0, .y = 0, .w = 16, .h = 16}, kWhite);
	list.PushTexturedRect(kIcons, {.x = 0, .y = 0, .w = 16, .h = 16}, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.batches.size(), 3U);
	EXPECT_EQ(draws.batches[0].texture, kIcons);
	EXPECT_EQ(draws.batches[0].count, 2U);
	EXPECT_EQ(draws.batches[1].texture, kPanel);
	EXPECT_EQ(draws.batches[1].first, 2U);
	EXPECT_EQ(draws.batches[2].texture, kIcons);
	EXPECT_EQ(draws.batches[2].first, 3U);
}

TEST(CanvasBatch, AClipStartsABatchWithItsRectInWindowPixels) {
	UIDrawList list;
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushBeginClip({.x = 100, .y = 40, .w = 80, .h = 8});
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushEndClip();
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.batches.size(), 3U);
	EXPECT_EQ(draws.batches[0].scissor, kWholeCanvas);
	EXPECT_EQ(draws.batches[1].scissor, (ScissorRect{.x = 325, .y = 50, .width = 100, .height = 10}));
	EXPECT_EQ(draws.batches[2].scissor, kWholeCanvas);
	EXPECT_EQ(draws.batches[2].first, 2U);
}

TEST(CanvasBatch, ANestedClipIsCutToTheOneAroundIt) {
	UIDrawList list;
	list.PushBeginClip({.x = 0, .y = 0, .w = 100, .h = 100});
	list.PushBeginClip({.x = 80, .y = 80, .w = 100, .h = 100});
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushEndClip();
	list.PushEndClip();

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.batches.size(), 1U);
	EXPECT_EQ(draws.batches[0].scissor, (ScissorRect{.x = 300, .y = 100, .width = 25, .height = 25}));
}

TEST(CanvasBatch, AClipWithNothingDrawnInsideMakesNoBatch) {
	UIDrawList list;
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);
	list.PushBeginClip({.x = 100, .y = 40, .w = 80, .h = 8});
	list.PushEndClip();
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.batches.size(), 1U);
	EXPECT_EQ(draws.batches[0].count, 2U);
}

TEST(CanvasBatch, AClipReachingOffTheCanvasIsCutToIt) {
	UIDrawList list;
	list.PushBeginClip({.x = -100, .y = 700, .w = 200, .h = 100});
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);

	const CanvasDraws draws = Build(list); // and left open: the list's end closes it

	ASSERT_EQ(draws.batches.size(), 1U);
	EXPECT_EQ(draws.batches[0].scissor, (ScissorRect{.x = 200, .y = 875, .width = 125, .height = 25}));
}

TEST(CanvasBatch, AnEndClipWithNoClipOpenIsIgnored) {
	UIDrawList list;
	list.PushEndClip();
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.batches.size(), 1U);
	EXPECT_EQ(draws.batches[0].scissor, kWholeCanvas);
}

// --- Instances: what each command asks the SDF shader to draw, in window pixels ---

TEST(CanvasBatch, ARectBecomesABoxInWindowPixels) {
	UIDrawList list;
	list.PushRect({.x = 100, .y = 40, .w = 80, .h = 8}, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.instances.size(), 1U);
	EXPECT_EQ(draws.instances[0].shape, static_cast<uint32_t>(CanvasShape::Box));
	EXPECT_EQ(draws.instances[0].a, glm::vec4(375.0F, 55.0F, 50.0F, 5.0F)); // center, half size
	EXPECT_EQ(draws.instances[0].b.x, 0.0F);                                // corner radius
}

// raylib's rule: the corner radius is roundness times half the shorter side.
TEST(CanvasBatch, ARoundedRectsCornerRadiusIsRoundnessTimesHalfItsShorterSide) {
	UIDrawList list;
	list.PushRoundedRect({.x = 0, .y = 0, .w = 80, .h = 20}, 0.5F, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.instances.size(), 1U);
	EXPECT_FLOAT_EQ(draws.instances[0].b.x, 5.0F * 1.25F);
}

// raylib draws a rect's outline inside it, but a rounded rect's outside it, its outer corners rounder by the width.
TEST(CanvasBatch, ARectOutlineIsInsideTheRectAndARoundedOneOutside) {
	UIDrawList list;
	list.PushRectLines({.x = 0, .y = 0, .w = 80, .h = 20}, 4.0F, kWhite);
	list.PushRoundedRectLines({.x = 0, .y = 0, .w = 80, .h = 20}, 0.5F, 4.0F, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.instances.size(), 2U);
	EXPECT_EQ(draws.instances[0].shape, static_cast<uint32_t>(CanvasShape::BoxOutline));
	EXPECT_EQ(draws.instances[0].a, glm::vec4(250.0F, 12.5F, 50.0F, 12.5F));
	EXPECT_FLOAT_EQ(draws.instances[0].b.y, 5.0F); // the width
	EXPECT_EQ(draws.instances[1].a, glm::vec4(250.0F, 12.5F, 55.0F, 17.5F));
	EXPECT_FLOAT_EQ(draws.instances[1].b.x, (5.0F + 4.0F) * 1.25F);
}

TEST(CanvasBatch, AnOutlineWiderThanHalfTheRectIsCutToIt) {
	UIDrawList list;
	list.PushRectLines({.x = 0, .y = 0, .w = 80, .h = 20}, 30.0F, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.instances.size(), 1U);
	EXPECT_FLOAT_EQ(draws.instances[0].b.y, 10.0F * 1.25F);
}

// The quad reaches a pixel past the shape, so its anti-aliased edge isn't cut off.
TEST(CanvasBatch, AShapesQuadReachesAPixelPastIt) {
	UIDrawList list;
	list.PushCircle({100, 100}, 8, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.instances.size(), 1U);
	EXPECT_EQ(draws.instances[0].quad, glm::vec4(314.0F, 114.0F, 22.0F, 22.0F)); // x, y, width, height
	EXPECT_EQ(draws.instances[0].a, glm::vec4(325.0F, 125.0F, 10.0F, 0.0F));     // center, radius
}

TEST(CanvasBatch, ATexturedRectCarriesItsSourceTexelsAndDrawsExactlyItsRect) {
	UIDrawList list;
	list.PushTexturedRect(kIcons, {.x = 100, .y = 40, .w = 80, .h = 8}, {.x = 16, .y = 0, .w = 32, .h = 32}, kWhite);

	const CanvasDraws draws = Build(list);

	ASSERT_EQ(draws.instances.size(), 1U);
	EXPECT_EQ(draws.instances[0].shape, static_cast<uint32_t>(CanvasShape::Textured));
	EXPECT_EQ(draws.instances[0].quad, glm::vec4(325.0F, 50.0F, 100.0F, 10.0F));
	EXPECT_EQ(draws.instances[0].a, glm::vec4(16.0F, 0.0F, 48.0F, 32.0F)); // texels, corner to corner
}

// Text is drawn in a later change (the SDF text atlas); for now it adds nothing.
TEST(CanvasBatch, TextAddsNoInstanceYet) {
	UIDrawList list;
	list.PushText("Play", 10, 10, 20, kWhite);

	EXPECT_TRUE(Build(list).instances.empty());
}

TEST(CanvasBatch, NothingDrawsIntoAnEmptyViewport) {
	UIDrawList list;
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);

	EXPECT_TRUE(Build(list, FitCanvasViewport({1280, 720}, 0, 0)).batches.empty());
}

} // namespace
