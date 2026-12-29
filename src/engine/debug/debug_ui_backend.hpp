#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include <flecs.h>
#include <glm/glm.hpp>

#include "engine/core/core.hpp"

struct ImDrawData; // Dear ImGui's draw lists for one frame; the Renderer draws them (RenderFrame::debug_ui)

namespace engine::debug {

// The pictures the Renderer makes for the debug UI, each only while a panel shows it.
enum class DebugImage : uint8_t {
	ShadowAtlas = 1, // the point and spot lights' shadow maps: bright is near the light, blue is empty
};

// Immediate-mode debug UI (tuning panels, debug buttons, editors). Game code draws through this
// interface so it never includes ImGui; reach it with GetDebugUi(world).
//
// Frame model: App opens the debug UI frame with BeginFrame (before any phase), so panel
// systems may call widgets from any phase up to and including OnUpdate — run panels whose buttons
// change game state in OnUpdate so the change lands this frame. The engine renders the result in
// the ecs::OnDebugUI phase: FinishFrame hands what the widgets draw to the RenderFrame, and the Renderer draws it on
// top of the scene and the 2D UI.
//
// Main thread only: ImGui's context is global and not thread-safe, so never mark a panel system
// .multi_threaded() (Flecs runs ordinary systems on the main thread even with set_threads > 1).
//
// This base class is the null adapter, which a world has until SetBackend gives it another: a headless world, or a build
// with the debug UI compiled out (ENABLE_DEBUG_UI=OFF). Every widget is a no-op, and BeginPanel and the widgets that
// report interaction return false, as they do while the UI is hidden, so panel code needs no #ifdefs. ImGuiDebugUi
// (debug/imgui/) is the real one; RunApp installs it.
//
//   auto& ui = debug::GetDebugUi(world);
//   if (ui.BeginPanel("Faults")) {
//       if (ui.Button("Force jam")) { ... }
//   }
//   ui.EndPanel(); // always pair with BeginPanel, even when it returned false
class IDebugUiBackend {
public:
	IDebugUiBackend() = default;
	IDebugUiBackend(const IDebugUiBackend&) = delete;
	IDebugUiBackend& operator=(const IDebugUiBackend&) = delete;
	IDebugUiBackend(IDebugUiBackend&&) = delete;
	IDebugUiBackend& operator=(IDebugUiBackend&&) = delete;
	virtual ~IDebugUiBackend() = default;

	// ── Visibility (toggled by input::kDebugUiToggleKey, which the game never sees) ──
	[[nodiscard]] virtual bool IsVisible() const { return false; }
	virtual void SetVisible(bool) {}

	// ── Frame ──
	// Opens the frame when visible, laid out over `display_size`. App calls it once per Frame, after the window's poll
	// has queued the input and before any system runs.
	virtual void BeginFrame(glm::vec2 /*display_size*/, float /*dt*/) {}
	// Ends this frame's widgets and returns what they draw, valid until the next frame opens. Null while hidden,
	// compiled out, or when the frame was already finished. ecs::OnDebugUI calls it, then App once
	// more to close a frame whose pipeline didn't run that phase.
	virtual const ImDrawData* FinishFrame() { return nullptr; }

	// ── Input capture ──
	// True while the debug UI wants this frame's mouse (pointer over / dragging from a panel) or
	// keyboard (an ImGui text field is active). InputModule withholds that input from InputState so
	// the game doesn't see it.
	[[nodiscard]] virtual bool CapturesMouse() const { return false; }
	[[nodiscard]] virtual bool CapturesKeyboard() const { return false; }

	// ── Panels ──
	// Opens a movable window. Returns false when hidden or collapsed: skip its contents, but still
	// call EndPanel.
	virtual bool BeginPanel(std::string_view) { return false; }
	virtual void EndPanel() {}
	// Where the next BeginPanel opens the first time it is shown, in pixels; afterwards the user's move or resize
	// wins. Call just before BeginPanel.
	virtual void SetNextPanelRect(core::Rect) {}
	// Collapsible section inside a panel. Returns true when expanded.
	virtual bool CollapsingHeader(std::string_view) { return false; }

	// ── Widgets ──
	virtual void Text(std::string_view) {}
	virtual void TextColored(core::Rgba, std::string_view) {}
	virtual bool Button(std::string_view) { return false; }
	virtual bool Checkbox(std::string_view, bool&) { return false; }
	virtual bool SliderInt(std::string_view, int&, int, int) { return false; }
	virtual bool SliderFloat(std::string_view, float&, float, float) { return false; }
	virtual bool InputText(std::string_view, std::string&) { return false; }
	virtual bool Selectable(std::string_view, bool) { return false; }
	virtual void ProgressBar(float, std::string_view) {}
	virtual void Tooltip(std::string_view) {} // shown while the previous widget is hovered
	// A line graph of `values` read as a ring from `offset` (the oldest sample), filling the available width at
	// `height` pixels (0 = default), with `overlay` drawn on top. The vertical scale starts at 0 and fits the data.
	// A label starting with "##" is an id only.
	virtual void PlotLines(std::string_view, std::span<const float>, size_t /*offset*/, std::string_view, float) {}
	virtual void Image(DebugImage, glm::vec2 /*size*/) {} // `size` in pixels
	// One series of PlotStacked: its values (a ring, as PlotLines reads them) and its color.
	struct PlotSeries {
		std::span<const float> values;
		core::Rgba color;
	};
	// A stacked area graph: each series drawn on top of the ones before it, its values read as a ring from `offset`
	// (the oldest sample). Every series has as many values as the first. Fills the available width at `height` pixels
	// (0 = default), with `overlay` drawn on top. The vertical scale starts at 0 and fits the tallest stack.
	virtual void
	PlotStacked(std::string_view, std::span<const PlotSeries>, size_t /*offset*/, std::string_view, float) {}

	// ── Trees ──
	// Expandable node; the expanded state persists by label (or id). Call TreePop only when it returned true.
	virtual bool TreeNode(std::string_view) { return false; }
	virtual void TreePop() {}

	// ── Tables ──
	// BeginTable returns false when hidden or clipped; call EndTable only when it returned true. Declare each column
	// with TableSetupColumn, then TableHeadersRow, then per row TableNextRow and a TableNextColumn per cell.
	struct TableSort {
		int column{-1}; // the primary sort column, or -1 when unsorted
		bool descending{false};
	};
	virtual bool BeginTable(std::string_view /*id*/, int /*columns*/, bool /*sortable*/) { return false; }
	// `width` > 0 fixes the column's width in pixels; 0 stretches it. An unsortable column ignores header clicks.
	virtual void TableSetupColumn(std::string_view /*label*/, float /*width*/, bool /*sortable*/) {}
	virtual void TableHeadersRow() {}
	virtual void TableNextRow() {}
	virtual bool TableNextColumn() { return false; }
	// The order the user picked by clicking a sortable table's headers. Valid after TableSetupColumn.
	[[nodiscard]] virtual TableSort TableSorting() { return {}; }
	virtual void EndTable() {}

	// ── Layout ──
	virtual void Separator() {}
	virtual void SameLine() {}
	virtual void PushId(int) {}
	virtual void PushId(std::string_view) {}
	virtual void PopId() {}
};

// Singleton: the world's debug UI. Never null once the debug module is imported, which every EngineContext does.
struct DebugUiSingleton {
	std::unique_ptr<IDebugUiBackend> backend;
};

// Makes `backend` the world's debug UI, replacing any other; call it between Frames. A null `backend` installs the null
// adapter.
void SetBackend(const flecs::world& world, std::unique_ptr<IDebugUiBackend> backend);

// The world's debug UI, for a panel to draw with. Fetch it each Frame rather than keep it: SetBackend replaces it.
[[nodiscard]] IDebugUiBackend& GetDebugUi(const flecs::world& world);

} // namespace engine::debug
