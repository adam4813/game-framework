#include <array>
#include <memory>
#include <vector>

#include <gtest/gtest.h>
#include <imgui.h>

#include "engine/app/app.hpp"
#include "engine/debug/imgui/imgui_debug_ui.hpp"
#include "engine/engine.hpp"

using engine::debug::ImGuiDebugUi;

namespace {

constexpr glm::vec2 kDisplay{1280.0f, 720.0f};
constexpr float kDt = 1.0f / 60.0f;

class ImGuiDebugUiTest : public ::testing::Test {
protected:
	void SetUp() override { ImGui::GetIO().IniFilename = nullptr; }

	// Widget centres in the test panel, as laid out by the last frame.
	struct Layout {
		glm::vec2 field{};
		glm::vec2 button{};
	};

	static glm::vec2 LastItemCentre() {
		const ImVec2 min = ImGui::GetItemRectMin();
		const ImVec2 max = ImGui::GetItemRectMax();
		return {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f};
	}

	// Runs one frame with a single panel holding a text field and a button, queuing `mouse` (and an
	// optional left-button state) as this frame's input.
	Layout Frame(const glm::vec2 mouse, const bool mouse_down = false) {
		ImGuiIO& io = ImGui::GetIO();
		io.AddMousePosEvent(mouse.x, mouse.y);
		io.AddMouseButtonEvent(0, mouse_down);
		ui.BeginFrame(kDisplay, kDt);
		Layout layout;
		if (ui.BeginPanel("Demo")) {
			ui.Text("some content so the panel has a size");
			ui.InputText("name", text);
			layout.field = LastItemCentre();
			ui.Button("press");
			layout.button = LastItemCentre();
		}
		ui.EndPanel();
		ui.EndFrame();
		return layout;
	}

	// Settles the panel's auto-size (ImGui hides a new window for its first frames).
	Layout Settle() {
		Layout layout;
		for (int i = 0; i < 3; ++i) {
			layout = Frame(kOffPanel);
		}
		return layout;
	}

	static constexpr glm::vec2 kOffPanel{1200.0f, 700.0f};
	static constexpr glm::vec2 kOnPanelTitle{70.0f, 66.0f}; // new windows open at (60, 60)

	ImGuiDebugUi ui;
	std::string text;
};

TEST_F(ImGuiDebugUiTest, hidden_by_default_and_panels_do_not_open) {
	EXPECT_FALSE(ui.IsVisible());

	ui.BeginFrame(kDisplay, kDt);
	EXPECT_FALSE(ui.BeginPanel("Demo"));
	ui.Text("ignored while hidden");
	ui.EndPanel();

	EXPECT_FALSE(ui.EndFrame());
}

TEST_F(ImGuiDebugUiTest, visible_panel_opens_and_frame_produces_draw_data) {
	ui.SetVisible(true);

	ui.BeginFrame(kDisplay, kDt);
	EXPECT_TRUE(ui.BeginPanel("Demo"));
	ui.EndPanel();

	EXPECT_TRUE(ui.EndFrame());
	EXPECT_FALSE(ui.EndFrame()) << "a second EndFrame in the same frame is a no-op";
}

TEST_F(ImGuiDebugUiTest, draw_data_asks_the_renderer_to_upload_the_font) {
	ui.SetVisible(true);
	ui.BeginFrame(kDisplay, kDt);
	ui.BeginPanel("Demo");
	ui.Text("text");
	ui.EndPanel();
	const ImDrawData* draw_data = ui.FinishFrame();

	ASSERT_NE(draw_data, nullptr);
	ASSERT_NE(draw_data->Textures, nullptr);
	ASSERT_EQ(draw_data->Textures->Size, 1);
	const ImTextureData& font = *draw_data->Textures->front();
	EXPECT_EQ(font.Status, ImTextureStatus_WantCreate);
	EXPECT_EQ(font.Format, ImTextureFormat_RGBA32) << "the format the Renderer uploads";
	EXPECT_NE(font.Pixels, nullptr);
}

TEST_F(ImGuiDebugUiTest, hidden_ui_opens_no_table_or_tree) {
	ui.BeginFrame(kDisplay, kDt);
	EXPECT_FALSE(ui.BeginTable("t", 2, true));
	EXPECT_FALSE(ui.TreeNode("node"));
	EXPECT_FALSE(ui.EndFrame());
}

TEST_F(ImGuiDebugUiTest, sortable_table_with_tree_rows_and_plots_draws) {
	ui.SetVisible(true);
	const std::array<float, 4> samples{1.0f, 3.0f, 2.0f, 5.0f};

	for (int frame = 0; frame < 3; ++frame) {
		ui.BeginFrame(kDisplay, kDt);
		ASSERT_TRUE(ui.BeginPanel("Stats"));
		const bool table = ui.BeginTable("systems", 3, true);
		if (frame < 2 && !table) { // a new window skips its items while it sizes itself
			ui.EndPanel();
			ui.EndFrame();
			continue;
		}
		ASSERT_TRUE(table);
		ui.TableSetupColumn("name", 0.0f, true);
		ui.TableSetupColumn("ms", 60.0f, true);
		ui.TableSetupColumn("history", 100.0f, false);
		ui.TableHeadersRow();
		const auto sort = ui.TableSorting();
		EXPECT_EQ(sort.column, 0) << "a sortable table starts sorted by its first column";
		EXPECT_FALSE(sort.descending);
		ui.TableNextRow();
		EXPECT_TRUE(ui.TableNextColumn());
		if (ui.TreeNode("module")) {
			ui.TreePop();
		}
		ui.TableNextColumn();
		ui.Text("1.0");
		ui.TableNextColumn();
		ui.PlotLines("##history", samples, 2, "", 14.0f);
		ui.EndTable();
		ui.EndPanel();
		EXPECT_TRUE(ui.EndFrame());
	}
}

TEST_F(ImGuiDebugUiTest, captures_mouse_only_while_pointer_is_over_a_panel) {
	ui.SetVisible(true);
	Settle();

	Frame(kOffPanel);
	EXPECT_FALSE(ui.CapturesMouse());

	Frame(kOnPanelTitle);
	EXPECT_TRUE(ui.CapturesMouse());
}

TEST_F(ImGuiDebugUiTest, hidden_ui_never_captures_input) {
	ui.SetVisible(true);
	Settle();
	Frame(kOnPanelTitle);
	ASSERT_TRUE(ui.CapturesMouse());

	ui.SetVisible(false);
	Frame(kOnPanelTitle);
	EXPECT_FALSE(ui.CapturesMouse());
	EXPECT_FALSE(ui.CapturesKeyboard());
}

TEST_F(ImGuiDebugUiTest, focused_panel_alone_does_not_capture_keyboard) {
	ui.SetVisible(true);
	Settle();

	// Click the title bar: focuses the panel without activating a widget.
	Frame(kOnPanelTitle, true);
	Frame(kOnPanelTitle, false);
	Frame(kOffPanel);

	EXPECT_FALSE(ui.CapturesKeyboard()) << "keyboard stays with the game unless a text field is active";
}

TEST_F(ImGuiDebugUiTest, holding_a_button_does_not_capture_keyboard) {
	ui.SetVisible(true);
	const glm::vec2 button = Settle().button;

	Frame(button, true);
	Frame(button, true); // button is now the active widget

	EXPECT_TRUE(ui.CapturesMouse());
	EXPECT_FALSE(ui.CapturesKeyboard()) << "game keys keep working while a panel widget is held";
}

TEST_F(ImGuiDebugUiTest, active_text_field_captures_keyboard) {
	ui.SetVisible(true);
	const glm::vec2 field = Settle().field;

	Frame(field, true);
	Frame(field, false);
	Frame(kOffPanel);

	EXPECT_TRUE(ui.CapturesKeyboard());
}

// ── Bindings that outlive the world ──

TEST(ImGuiDebugUiShutdown, a_binding_shuts_down_while_the_context_is_still_open) {
	auto ui = std::make_unique<ImGuiDebugUi>();
	static int binding; // stands in for a platform binding's state on ImGui's IO
	ImGui::GetIO().BackendPlatformUserData = &binding;
	bool context_open_at_shutdown = false;
	engine::debug::OnImGuiShutdown([&context_open_at_shutdown] {
		context_open_at_shutdown = ImGui::GetCurrentContext() != nullptr;
		ImGui::GetIO().BackendPlatformUserData = nullptr;
	});

	ui.reset();

	EXPECT_TRUE(context_open_at_shutdown);
	EXPECT_EQ(ImGui::GetCurrentContext(), nullptr);
}

TEST(ImGuiDebugUiShutdown, bindings_shut_down_once_newest_first) {
	auto ui = std::make_unique<ImGuiDebugUi>();
	std::vector<int> order;
	engine::debug::OnImGuiShutdown([&order] { order.push_back(1); });
	engine::debug::OnImGuiShutdown([&order] { order.push_back(2); });

	ui.reset();
	const ImGuiDebugUi later; // a later debug UI doesn't run them again

	EXPECT_EQ(order, (std::vector<int>{2, 1}));
}

// ── In a world ──

TEST(ImGuiDebugUiWorld, a_visible_ui_reaches_the_render_frame_and_a_hidden_one_does_not) {
	engine::EngineContext ctx;
	auto& world = *ctx.GetWorld();
	engine::debug::SetBackend(world, std::make_unique<ImGuiDebugUi>());
	ImGui::GetIO().IniFilename = nullptr;
	const engine::App app{&ctx};

	app.Tick();
	EXPECT_EQ(world.get<engine::render::RenderFrame>().debug_ui, nullptr);

	engine::debug::GetDebugUi(world).SetVisible(true);
	app.Tick();
	EXPECT_NE(world.get<engine::render::RenderFrame>().debug_ui, nullptr);

	engine::debug::GetDebugUi(world).SetVisible(false);
	app.Tick();
	EXPECT_EQ(world.get<engine::render::RenderFrame>().debug_ui, nullptr);
}

} // namespace
