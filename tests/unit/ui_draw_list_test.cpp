#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "engine_world.hpp"

// The one 2D list: everything a Frame draws in 2D (a scene's overlay, the UI, debug overlays) is pushed onto the
// draw2d::DrawList and reaches the Renderer as RenderFrame::canvas, in layer order.
namespace {

using engine::core::Rect;
using engine::core::Rgba;
using engine::pathfinding::PathAgent;
using engine::render::Camera;
using engine::scene::SceneBase;
using engine::spatial::Transform;

constexpr Rgba kWhite{.r = 255, .g = 255, .b = 255, .a = 255};

// Each 2D command of the Frame's Canvas as a short line: "text:<text>", "line", "circle", "rect".
std::vector<std::string> CanvasOf(const flecs::world& world) {
	std::vector<std::string> draws;
	for (const engine::draw2d::DrawCommand& cmd : world.get<engine::render::RenderFrame>().canvas) {
		switch (cmd.kind) {
		case engine::draw2d::DrawKind::Text: draws.push_back("text:" + cmd.text); break;
		case engine::draw2d::DrawKind::Line: draws.emplace_back("line"); break;
		case engine::draw2d::DrawKind::Circle: draws.emplace_back("circle"); break;
		case engine::draw2d::DrawKind::Rect: draws.emplace_back("rect"); break;
		default: break;
		}
	}
	return draws;
}

// Where `draw` first is in `draws`; draws.size() when never.
size_t IndexOf(const std::vector<std::string>& draws, const std::string_view draw) {
	return static_cast<size_t>(std::ranges::find(draws, draw) - draws.begin());
}

struct OverlaySceneTag {};

// A scene whose DrawUI pushes one text: the Lights scene's frame stats, say.
class OverlayScene final : public SceneBase {
public:
	void DrawUI(const flecs::world&, const engine::input::InputState&, engine::draw2d::DrawList& list) override {
		list.PushText("overlay", 16.0F, 14.0F, 20.0F, kWhite);
	}
};

// The full engine, with the pathfinding module, a camera at the origin looking down -Z, the
// path debug draw switched on, and OverlayScene active.
struct ListWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();

	ListWorld() {
		ctx->GetModuleRegistry().Import(World(), {"pathfinding"});
		engine::scene::RegisterScene<OverlaySceneTag>(World(), std::make_shared<OverlayScene>());
		engine::scene::ActivateScene<OverlaySceneTag>(World());
		World().entity("Cam").set<Transform>({}).set<Camera>({});
		// The system starts disabled, and a query skips disabled entities, so find it by its path.
		World().lookup("engine::pathfinding::PathfindingModule::PathDebugDrawSystem").enable();
	}

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void Step() const { engine::fixed_step::RunFrame(World(), 1.0F / 60.0F); }
};

} // namespace

// The old order, from when each drew on its own: the scene overlay under every UI element (even one on
// a high layer), and the path debug overlay over all of it.
TEST(UiDrawList, SceneOverlayUiAndDebugOverlayReachTheFrameInLayerOrder) {
	const ListWorld w;
	w.World()
		.entity("Label")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 200, .h = 40}})
		.set<engine::ui::UIElement>({.z_index = 1000})
		.set<engine::ui::Label>({.text = "label"});
	w.World().entity().set<PathAgent>(
		{.waypoints = std::make_shared<const std::vector<glm::vec3>>(
			 std::vector<glm::vec3>{{-1.0F, 0.0F, -5.0F}, {1.0F, 0.0F, -7.0F}}
		 )}
	);

	w.Step();

	const std::vector<std::string> draws = CanvasOf(w.World());
	const size_t overlay = IndexOf(draws, "text:overlay");
	const size_t label = IndexOf(draws, "text:label");
	const size_t line = IndexOf(draws, "line");
	ASSERT_LT(overlay, draws.size());
	ASSERT_LT(label, draws.size());
	ASSERT_LT(line, draws.size());
	EXPECT_LT(overlay, label);
	EXPECT_LT(label, line);
}

// Extraction empties the list, so nothing pushed this Frame is drawn again the next, and a world with no Renderer
// doesn't grow it.
TEST(UiDrawList, TheListIsEmptyAfterAFrame) {
	const ListWorld w;
	w.Step();
	w.Step();

	EXPECT_EQ(std::ranges::count(CanvasOf(w.World()), "text:overlay"), 1);
	EXPECT_TRUE(w.World().get<engine::draw2d::DrawList>().commands.empty());
}

// A Text command with no font of its own names the world's default font, so the Renderer needs no world to find it.
TEST(UiDrawList, TextWithNoFontNamesTheDefaultFont) {
	const ListWorld w;
	w.Step();

	const auto& canvas = w.World().get<engine::render::RenderFrame>().canvas;
	const auto overlay = std::ranges::find(canvas, std::string{"overlay"}, &engine::draw2d::DrawCommand::text);
	ASSERT_NE(overlay, canvas.end());
	EXPECT_EQ(overlay->font, engine::font::DefaultFontOf(w.World()).id());
}

// An overlay that pushes without choosing a layer lands on layer 0, whatever z_index the UI build ended on.
TEST(UiDrawList, AnOverlayPushedWithoutALayerIsOnLayerZero) {
	const test_support::EngineWorld w;
	w.World()
		.entity("Raised")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 100, .h = 40}})
		.set<engine::ui::UIElement>({.z_index = 50})
		.set<engine::ui::Panel>({});
	test_support::RunSystem(w.World(), "UIBuildDrawList");

	auto& list = w.World().get_mut<engine::draw2d::DrawList>();
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);

	EXPECT_EQ(list.commands.front().layer, 50);
	EXPECT_EQ(list.commands.back().layer, 0);
}
