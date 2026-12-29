#ifdef ENGINE_DEBUG_UI

#include "imgui_debug_ui.hpp"

#include <algorithm>
#include <cfloat>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_stdlib.h>

namespace engine::debug {

namespace {

// Fallback frame time for a zero/negative dt (first frame); ImGui asserts on DeltaTime <= 0.
constexpr float kFallbackDeltaTime = 1.0f / 60.0f;

// PlotStacked's height when the caller gives none, in pixels.
constexpr float kDefaultStackedPlotHeight = 60.0f;

// ImGui takes NUL-terminated labels; debug UI call rates make the copy irrelevant.
std::string NulTerminated(const std::string_view s) { return std::string(s); }

// What OnImGuiShutdown registered. Global like ImGui's context, which it belongs to.
std::vector<std::function<void()>>& ShutdownHooks() {
	static std::vector<std::function<void()>> hooks;
	return hooks;
}

} // namespace

void OnImGuiShutdown(std::function<void()> shutdown) { ShutdownHooks().push_back(std::move(shutdown)); }

ImGuiDebugUi::ImGuiDebugUi() {
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGui::StyleColorsDark();
	// The Renderer handles the texture requests the draw data carries (the font atlas, and glyphs added to it later).
	ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
}

ImGuiDebugUi::~ImGuiDebugUi() {
	// Moved out first, so a hook that registers another can't grow the list under the loop.
	auto hooks = std::move(ShutdownHooks());
	ShutdownHooks().clear();
	for (auto hook = hooks.rbegin(); hook != hooks.rend(); ++hook) {
		(*hook)();
	}
	ImGui::DestroyContext();
}

void ImGuiDebugUi::BeginFrame(const glm::vec2 display_size, const float dt) {
	capturesMouse_ = false;
	capturesKeyboard_ = false;
	if (!visible_) {
		return;
	}

	ImGuiIO& io = ImGui::GetIO();
	io.DisplaySize = {display_size.x, display_size.y};
	io.DeltaTime = dt > 0.0f ? dt : kFallbackDeltaTime;
	ImGui::NewFrame();
	frameActive_ = true;

	// NewFrame refreshes the Want* flags from this frame's queued input, so the game can be gated
	// on them before any system reads input. Keyboard uses WantTextInput, not WantCaptureKeyboard:
	// the latter is also true while any widget is active (dragging a slider, holding a button),
	// which would freeze game keys during ordinary panel use.
	capturesMouse_ = io.WantCaptureMouse;
	capturesKeyboard_ = io.WantTextInput;
}

bool ImGuiDebugUi::EndFrame() {
	if (!frameActive_) {
		return false;
	}
	frameActive_ = false;
	ImGui::Render();
	return true;
}

const ImDrawData* ImGuiDebugUi::FinishFrame() { return EndFrame() ? ImGui::GetDrawData() : nullptr; }

// ── Panels ──

bool ImGuiDebugUi::BeginPanel(const std::string_view title) {
	if (!frameActive_) {
		return false;
	}
	return ImGui::Begin(NulTerminated(title).c_str());
}

void ImGuiDebugUi::EndPanel() {
	if (frameActive_) {
		ImGui::End();
	}
}

void ImGuiDebugUi::SetNextPanelRect(const core::Rect rect) {
	if (frameActive_) {
		ImGui::SetNextWindowPos({rect.x, rect.y}, ImGuiCond_FirstUseEver);
		ImGui::SetNextWindowSize({rect.w, rect.h}, ImGuiCond_FirstUseEver);
	}
}

bool ImGuiDebugUi::CollapsingHeader(const std::string_view label) {
	return frameActive_ && ImGui::CollapsingHeader(NulTerminated(label).c_str());
}

// ── Widgets ──

void ImGuiDebugUi::Text(const std::string_view text) {
	if (frameActive_) {
		ImGui::TextUnformatted(text.data(), text.data() + text.size());
	}
}

void ImGuiDebugUi::TextColored(const core::Rgba color, const std::string_view text) {
	if (!frameActive_) {
		return;
	}
	ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(color.r, color.g, color.b, color.a));
	ImGui::TextUnformatted(text.data(), text.data() + text.size());
	ImGui::PopStyleColor();
}

bool ImGuiDebugUi::Button(const std::string_view label) {
	return frameActive_ && ImGui::Button(NulTerminated(label).c_str());
}

bool ImGuiDebugUi::Checkbox(const std::string_view label, bool& value) {
	return frameActive_ && ImGui::Checkbox(NulTerminated(label).c_str(), &value);
}

bool ImGuiDebugUi::SliderInt(const std::string_view label, int& value, const int min, const int max) {
	return frameActive_ && ImGui::SliderInt(NulTerminated(label).c_str(), &value, min, max);
}

bool ImGuiDebugUi::SliderFloat(const std::string_view label, float& value, const float min, const float max) {
	return frameActive_ && ImGui::SliderFloat(NulTerminated(label).c_str(), &value, min, max);
}

bool ImGuiDebugUi::InputText(const std::string_view label, std::string& value) {
	return frameActive_ && ImGui::InputText(NulTerminated(label).c_str(), &value);
}

bool ImGuiDebugUi::Selectable(const std::string_view label, const bool selected) {
	return frameActive_ && ImGui::Selectable(NulTerminated(label).c_str(), selected);
}

void ImGuiDebugUi::ProgressBar(const float fraction, const std::string_view label) {
	if (frameActive_) {
		ImGui::ProgressBar(fraction, {-1.0f, 0.0f}, label.empty() ? nullptr : NulTerminated(label).c_str());
	}
}

void ImGuiDebugUi::Tooltip(const std::string_view text) {
	if (frameActive_ && ImGui::IsItemHovered()) {
		ImGui::SetTooltip("%s", NulTerminated(text).c_str());
	}
}

void ImGuiDebugUi::Image(const DebugImage image, const glm::vec2 size) {
	if (frameActive_) {
		ImGui::Image(static_cast<ImTextureID>(image), {size.x, size.y});
	}
}

void ImGuiDebugUi::PlotLines(
	const std::string_view label,
	const std::span<const float> values,
	const size_t offset,
	const std::string_view overlay,
	const float height
) {
	if (!frameActive_) {
		return;
	}
	ImGui::PlotLines(
		NulTerminated(label).c_str(),
		values.data(),
		static_cast<int>(values.size()),
		static_cast<int>(offset),
		overlay.empty() ? nullptr : NulTerminated(overlay).c_str(),
		0.0f,
		FLT_MAX,
		{-FLT_MIN, height}
	);
}

void ImGuiDebugUi::PlotStacked(
	const std::string_view label,
	const std::span<const PlotSeries> series,
	const size_t offset,
	const std::string_view overlay,
	const float height
) {
	if (!frameActive_ || series.empty()) {
		return;
	}
	const size_t count = series.front().values.size();
	const ImVec2 origin = ImGui::GetCursorScreenPos();
	const ImVec2 size{ImGui::GetContentRegionAvail().x, height > 0.0f ? height : kDefaultStackedPlotHeight};
	ImGui::PushID(NulTerminated(label).c_str());
	ImGui::Dummy(size);
	ImGui::PopID();

	ImDrawList& draw = *ImGui::GetWindowDrawList();
	const ImVec2 corner{origin.x + size.x, origin.y + size.y};
	draw.AddRectFilled(origin, corner, ImGui::GetColorU32(ImGuiCol_FrameBg));

	// The sample at position i (0 = oldest) of a series.
	const auto sample = [&](const PlotSeries& s, const size_t i) { return s.values[(offset + i) % count]; };
	float top = 0.0f;
	for (size_t i = 0; i < count; ++i) {
		float stack = 0.0f;
		for (const auto& s : series) {
			stack += sample(s, i);
		}
		top = std::max(top, stack);
	}
	if (count >= 2 && top > 0.0f) {
		const float step = size.x / static_cast<float>(count - 1);
		const auto y = [&](const float value) { return corner.y - value / top * size.y; };
		// Each segment between two samples, one trapezoid per series on top of the series below it.
		for (size_t i = 0; i + 1 < count; ++i) {
			const float x0 = origin.x + step * static_cast<float>(i);
			const float x1 = x0 + step;
			float base0 = 0.0f;
			float base1 = 0.0f;
			for (const auto& s : series) {
				const float top0 = base0 + sample(s, i);
				const float top1 = base1 + sample(s, i + 1);
				draw.AddQuadFilled(
					{x0, y(base0)},
					{x0, y(top0)},
					{x1, y(top1)},
					{x1, y(base1)},
					IM_COL32(s.color.r, s.color.g, s.color.b, s.color.a)
				);
				base0 = top0;
				base1 = top1;
			}
		}
	}
	if (!overlay.empty()) {
		const ImVec2 text = ImGui::CalcTextSize(overlay.data(), overlay.data() + overlay.size());
		draw.AddText(
			{origin.x + (size.x - text.x) * 0.5f, origin.y + ImGui::GetStyle().FramePadding.y},
			ImGui::GetColorU32(ImGuiCol_Text),
			overlay.data(),
			overlay.data() + overlay.size()
		);
	}
}

// ── Trees ──

bool ImGuiDebugUi::TreeNode(const std::string_view label) {
	return frameActive_ && ImGui::TreeNodeEx(NulTerminated(label).c_str(), ImGuiTreeNodeFlags_SpanFullWidth);
}

void ImGuiDebugUi::TreePop() {
	if (frameActive_) {
		ImGui::TreePop();
	}
}

// ── Tables ──

bool ImGuiDebugUi::BeginTable(const std::string_view id, const int columns, const bool sortable) {
	if (!frameActive_) {
		return false;
	}
	ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable;
	if (sortable) {
		flags |= ImGuiTableFlags_Sortable;
	}
	return ImGui::BeginTable(NulTerminated(id).c_str(), columns, flags);
}

void ImGuiDebugUi::TableSetupColumn(const std::string_view label, const float width, const bool sortable) {
	if (!frameActive_) {
		return;
	}
	ImGuiTableColumnFlags flags = width > 0.0f ? ImGuiTableColumnFlags_WidthFixed : ImGuiTableColumnFlags_WidthStretch;
	if (!sortable) {
		flags |= ImGuiTableColumnFlags_NoSort;
	}
	ImGui::TableSetupColumn(NulTerminated(label).c_str(), flags, width);
}

void ImGuiDebugUi::TableHeadersRow() {
	if (frameActive_) {
		ImGui::TableHeadersRow();
	}
}

void ImGuiDebugUi::TableNextRow() {
	if (frameActive_) {
		ImGui::TableNextRow();
	}
}

bool ImGuiDebugUi::TableNextColumn() { return frameActive_ && ImGui::TableNextColumn(); }

IDebugUiBackend::TableSort ImGuiDebugUi::TableSorting() {
	if (!frameActive_) {
		return {};
	}
	// The caller sorts every frame, so the dirty flag ImGui raises on a header click carries nothing extra.
	const ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs();
	if (specs == nullptr || specs->SpecsCount == 0) {
		return {};
	}
	return {
		.column = specs->Specs[0].ColumnIndex,
		.descending = specs->Specs[0].SortDirection == ImGuiSortDirection_Descending,
	};
}

void ImGuiDebugUi::EndTable() {
	if (frameActive_) {
		ImGui::EndTable();
	}
}

// ── Layout ──

void ImGuiDebugUi::Separator() {
	if (frameActive_) {
		ImGui::Separator();
	}
}

void ImGuiDebugUi::SameLine() {
	if (frameActive_) {
		ImGui::SameLine();
	}
}

void ImGuiDebugUi::PushId(const int id) {
	if (frameActive_) {
		ImGui::PushID(id);
	}
}

void ImGuiDebugUi::PushId(const std::string_view id) {
	if (frameActive_) {
		ImGui::PushID(id.data(), id.data() + id.size());
	}
}

void ImGuiDebugUi::PopId() {
	if (frameActive_) {
		ImGui::PopID();
	}
}

} // namespace engine::debug

#endif // ENGINE_DEBUG_UI
