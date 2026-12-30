#include "gpu_timings_panel.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <vector>

#include "engine/core/core.hpp"
#include "engine/debug/debug.hpp"
#include "engine/ecs/ecs.hpp"

namespace engine::dev_panels {

namespace {

// Opens right of the System Stats panel.
constexpr core::Rect kPanelRect{.x = 600.0f, .y = 130.0f, .w = 360.0f, .h = 300.0f};
constexpr float kGraphHeight = 80.0f;
constexpr float kMsColumnWidth = 80.0f;

// A pass's color in the table and the graph, by its row; repeats past the last.
constexpr std::array<core::Rgba, 8> kPassColors{{
	{.r = 86, .g = 156, .b = 214, .a = 255},
	{.r = 230, .g = 159, .b = 0, .a = 255},
	{.r = 0, .g = 158, .b = 115, .a = 255},
	{.r = 204, .g = 121, .b = 167, .a = 255},
	{.r = 240, .g = 228, .b = 66, .a = 255},
	{.r = 213, .g = 94, .b = 0, .a = 255},
	{.r = 120, .g = 200, .b = 240, .a = 255},
	{.r = 170, .g = 170, .b = 170, .a = 255},
}};

core::Rgba PassColor(const size_t row) { return kPassColors[row % kPassColors.size()]; }

void DrawTimings(debug::IDebugUiBackend& ui, const render::GpuTiming timing, const GpuTimingsHistory& history) {
	if (timing == render::GpuTiming::NotSupported) {
		ui.Text("Not supported: no timestamp-query on this GPU (or this Renderer).");
		return;
	}
	if (timing == render::GpuTiming::Coarse) {
		ui.TextColored(core::colors::Boost, "Coarse: the browser rounds GPU times to 100 us.");
	}
	if (history.passes.empty()) {
		ui.Text("Waiting for the first timings...");
		return;
	}

	if (ui.BeginTable("##gpu_passes", 2, false)) {
		ui.TableSetupColumn("Pass", 0.0f, false);
		ui.TableSetupColumn("ms", kMsColumnWidth, false);
		ui.TableHeadersRow();
		for (size_t row = 0; row < history.passes.size(); ++row) {
			const auto& pass = history.passes[row];
			ui.TableNextRow();
			ui.TableNextColumn();
			ui.TextColored(PassColor(row), pass.name);
			ui.TableNextColumn();
			ui.Text(std::format("{:.3f}", pass.average_ms));
		}
		ui.TableNextRow();
		ui.TableNextColumn();
		ui.Text("Total");
		ui.TableNextColumn();
		ui.Text(std::format("{:.3f}", history.TotalMs()));
		ui.EndTable();
	}

	std::vector<debug::IDebugUiBackend::PlotSeries> series;
	series.reserve(history.passes.size());
	for (size_t row = 0; row < history.passes.size(); ++row) {
		series.push_back({.values = history.passes[row].ms, .color = PassColor(row)});
	}
	ui.PlotStacked("##gpu_history", series, history.oldest, "ms per Frame", kGraphHeight);
}

} // namespace

void GpuTimingsHistory::Record(const std::span<const render::GpuPassTime> frame) {
	for (auto& pass : passes) {
		pass.ms[oldest] = 0.0f;
	}
	for (const auto& time : frame) {
		auto found = std::ranges::find(passes, time.pass, &Pass::name);
		if (found == passes.end()) {
			passes.push_back({.name = std::string(time.pass)});
			found = std::prev(passes.end());
		}
		found->ms[oldest] = static_cast<float>(time.ms);
	}
	oldest = (oldest + 1) % kSamples;
	recorded = std::min(recorded + 1, kSamples);

	const size_t window = std::min(recorded, kAverageWindow);
	for (auto& pass : passes) {
		float sum = 0.0f;
		for (size_t back = 1; back <= window; ++back) {
			sum += pass.ms[(oldest + kSamples - back) % kSamples];
		}
		pass.average_ms = sum / static_cast<float>(window);
	}
}

float GpuTimingsHistory::TotalMs() const {
	float total = 0.0f;
	for (const auto& pass : passes) {
		total += pass.average_ms;
	}
	return total;
}

void RegisterGpuTimingsPanel(const flecs::world& world) {
	world.component<GpuTimingsHistory>();
	world.set<GpuTimingsHistory>({});

	// RenderStats holds what the last Render read back, so each Frame records it once. Runs whether or not the panel
	// is open, so the graph has a history when it opens.
	world.system("GpuTimingsRecord").kind(flecs::PostFrame).run([](const flecs::iter& it) {
		const auto& passes = it.stage().get<render::RenderStats>().gpu_passes;
		if (!passes.empty()) {
			it.stage().get_mut<GpuTimingsHistory>().Record(passes);
		}
	});

	world.system("GpuTimingsPanel").kind(flecs::OnUpdate).run([](const flecs::iter& it) {
		auto& ui = debug::GetDebugUi(it.stage());
		ui.SetNextPanelRect(kPanelRect);
		if (ui.BeginPanel("GPU Timings")) {
			DrawTimings(ui, it.stage().get<render::RenderStats>().gpu_timing, it.stage().get<GpuTimingsHistory>());
		}
		ui.EndPanel();
	});
}

} // namespace engine::dev_panels
