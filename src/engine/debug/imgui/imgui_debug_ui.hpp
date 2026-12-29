#pragma once

#include <functional>

#include <glm/glm.hpp>

#include "engine/debug/debug_ui_backend.hpp"

namespace engine::debug {

// Runs `shutdown` when the debug UI closes ImGui's context, just before it does. An imgui binding that the window or
// the Renderer starts (imgui_impl_sdl3, imgui_impl_wgpu) registers its Shutdown here, because the world, which owns
// the debug UI, closes before them and ImGui must not close with a binding still attached. Each runs once, newest
// first. Call it while an ImGuiDebugUi is alive. Compiled only with ENGINE_DEBUG_UI.
void OnImGuiShutdown(std::function<void()> shutdown);

// The debug UI on Dear ImGui: its context, frame and widgets. It knows nothing about the window or the GPU: the window
// adapter queues input on ImGui's IO before App calls BeginFrame, and FinishFrame's draw data reaches the Renderer
// through the RenderFrame, with the textures it needs uploaded. A DebugImage's texture id there is its enum value,
// which the Renderer replaces with the picture. One per process, since ImGui's context is
// global: to replace one with another, SetBackend(world, nullptr) first.
class ImGuiDebugUi final : public IDebugUiBackend {
public:
	ImGuiDebugUi();
	~ImGuiDebugUi() override;
	ImGuiDebugUi(const ImGuiDebugUi&) = delete;
	ImGuiDebugUi& operator=(const ImGuiDebugUi&) = delete;

	// Finishes the frame. Returns true when ImGui draw data is ready to render; false when hidden or
	// the frame was already ended (safe to call more than once per frame).
	bool EndFrame();

	// ── IDebugUiBackend ──
	// Input for this frame must already be queued on ImGui's IO.
	void BeginFrame(glm::vec2 display_size, float dt) override;
	const ImDrawData* FinishFrame() override;
	[[nodiscard]] bool IsVisible() const override { return visible_; }
	void SetVisible(bool visible) override { visible_ = visible; }
	// Valid after BeginFrame; always false while hidden.
	[[nodiscard]] bool CapturesMouse() const override { return capturesMouse_; }
	[[nodiscard]] bool CapturesKeyboard() const override { return capturesKeyboard_; }

	bool BeginPanel(std::string_view title) override;
	void EndPanel() override;
	void SetNextPanelRect(core::Rect rect) override;
	bool CollapsingHeader(std::string_view label) override;

	void Text(std::string_view text) override;
	void TextColored(core::Rgba color, std::string_view text) override;
	bool Button(std::string_view label) override;
	bool Checkbox(std::string_view label, bool& value) override;
	bool SliderInt(std::string_view label, int& value, int min, int max) override;
	bool SliderFloat(std::string_view label, float& value, float min, float max) override;
	bool InputText(std::string_view label, std::string& value) override;
	bool Selectable(std::string_view label, bool selected) override;
	void ProgressBar(float fraction, std::string_view label) override;
	void Tooltip(std::string_view text) override;
	void Image(DebugImage image, glm::vec2 size) override;
	void PlotLines(
		std::string_view label,
		std::span<const float> values,
		size_t offset,
		std::string_view overlay,
		float height
	) override;
	void PlotStacked(
		std::string_view label,
		std::span<const PlotSeries> series,
		size_t offset,
		std::string_view overlay,
		float height
	) override;

	bool TreeNode(std::string_view label) override;
	void TreePop() override;

	bool BeginTable(std::string_view id, int columns, bool sortable) override;
	void TableSetupColumn(std::string_view label, float width, bool sortable) override;
	void TableHeadersRow() override;
	void TableNextRow() override;
	bool TableNextColumn() override;
	[[nodiscard]] TableSort TableSorting() override;
	void EndTable() override;

	void Separator() override;
	void SameLine() override;
	void PushId(int id) override;
	void PushId(std::string_view id) override;
	void PopId() override;

private:
	bool visible_{false};
	bool frameActive_{false};
	bool capturesMouse_{false};
	bool capturesKeyboard_{false};
};

} // namespace engine::debug
