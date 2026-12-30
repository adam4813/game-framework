// The GPU timings panel: the history it keeps of the Renderer's pass times (rolling averages, the total), and what it
// shows for a device with and without timestamp-query.

#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <gtest/gtest.h>

#include "engine/dev_panels/gpu_timings_panel.hpp"
#include "engine/engine.hpp"

using engine::debug::IDebugUiBackend;
using engine::dev_panels::GpuTimingsHistory;
using engine::render::GpuPassTime;
using engine::render::GpuTiming;
using engine::render::RenderStats;

namespace {

// ── History ──

TEST(GpuTimingsHistory, AveragesEachPassOverTheFramesRecorded) {
	GpuTimingsHistory history;
	for (int i = 0; i < 3; ++i) {
		const GpuPassTime frame[] = {{"opaque", 2.0}, {"ui", 1.0}};
		history.Record(frame);
	}
	const GpuPassTime late[] = {{"opaque", 5.0}}; // no "ui" this Frame: it counts as 0
	history.Record(late);

	ASSERT_EQ(history.passes.size(), 2U);
	EXPECT_EQ(history.passes[0].name, "opaque");
	EXPECT_FLOAT_EQ(history.passes[0].average_ms, 2.75F);
	EXPECT_EQ(history.passes[1].name, "ui");
	EXPECT_FLOAT_EQ(history.passes[1].average_ms, 0.75F);
	EXPECT_FLOAT_EQ(history.TotalMs(), 3.5F);
}

TEST(GpuTimingsHistory, APassThatStartsLateAveragesAsZeroBeforeIt) {
	GpuTimingsHistory history;
	for (int i = 0; i < 3; ++i) {
		const GpuPassTime frame[] = {{"opaque", 1.0}};
		history.Record(frame);
	}
	const GpuPassTime with_bloom[] = {{"opaque", 1.0}, {"bloom", 4.0}};
	history.Record(with_bloom);

	ASSERT_EQ(history.passes.size(), 2U);
	EXPECT_EQ(history.passes[1].name, "bloom");
	EXPECT_FLOAT_EQ(history.passes[1].average_ms, 1.0F);
}

TEST(GpuTimingsHistory, TheAverageForgetsFramesOlderThanItsWindow) {
	GpuTimingsHistory history;
	for (int i = 0; i < 40; ++i) {
		const GpuPassTime slow[] = {{"opaque", 1.0}};
		history.Record(slow);
	}
	for (size_t i = 0; i < GpuTimingsHistory::kAverageWindow; ++i) {
		const GpuPassTime fast[] = {{"opaque", 3.0}};
		history.Record(fast);
	}

	EXPECT_FLOAT_EQ(history.passes[0].average_ms, 3.0F);
}

// ── The panel ──

// A debug UI with every panel open and every table shown, that keeps the text the panels write.
class RecordingDebugUi final : public IDebugUiBackend {
public:
	std::string text; // every Text and TextColored this Frame, one per line
	int stacked_series{-1};

	bool BeginPanel(std::string_view) override { return true; }
	void Text(const std::string_view line) override { text.append(line).append("\n"); }
	void TextColored(engine::core::Rgba, const std::string_view line) override { Text(line); }
	bool BeginTable(std::string_view, int, bool) override { return true; }
	void
	PlotStacked(std::string_view, const std::span<const PlotSeries> series, size_t, std::string_view, float) override {
		stacked_series = static_cast<int>(series.size());
	}
};

struct PanelWorld {
	engine::EngineContext ctx;
	flecs::world& world = *ctx.GetWorld();
	RecordingDebugUi& ui = Install();

	RecordingDebugUi& Install() {
		auto backend = std::make_unique<RecordingDebugUi>();
		auto& installed = *backend;
		engine::debug::SetBackend(world, std::move(backend));
		return installed;
	}

	// Runs one Frame after a Render that reported `stats`, and returns what the panels wrote.
	std::string Frame(const RenderStats& stats) {
		world.get_mut<RenderStats>() = stats;
		ui.text.clear();
		engine::fixed_step::RunFrame(world, 1.0F / 60.0F);
		return ui.text;
	}
};

TEST(GpuTimingsPanel, SaysNotSupportedWithoutTimestampQuery) {
	PanelWorld panel;

	const std::string text = panel.Frame({.gpu_timing = GpuTiming::NotSupported});

	EXPECT_NE(text.find("Not supported"), std::string::npos) << text;
}

TEST(GpuTimingsPanel, ShowsARowPerPassATotalAndTheHistoryGraph) {
	PanelWorld panel;
	const RenderStats stats{.gpu_timing = GpuTiming::Precise, .gpu_passes = {{"opaque", 2.0}, {"ui", 0.5}}};

	panel.Frame(stats); // the panel draws before this Frame's record, so its numbers show from the next Frame
	const std::string text = panel.Frame(stats);

	EXPECT_NE(text.find("opaque\n2.000\n"), std::string::npos) << text;
	EXPECT_NE(text.find("ui\n0.500\n"), std::string::npos) << text;
	EXPECT_NE(text.find("Total\n2.500\n"), std::string::npos) << text;
	EXPECT_EQ(text.find("Coarse"), std::string::npos) << text;
	EXPECT_EQ(panel.ui.stacked_series, 2);
}

TEST(GpuTimingsPanel, MarksABrowsersNumbersCoarse) {
	PanelWorld panel;

	const std::string text = panel.Frame({.gpu_timing = GpuTiming::Coarse, .gpu_passes = {{"opaque", 0.1}}});

	EXPECT_NE(text.find("Coarse"), std::string::npos) << text;
}

} // namespace
