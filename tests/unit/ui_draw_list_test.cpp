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
// UIDrawList and reaches the platform through its one flush, in layer order.
namespace {

using engine::core::Rect;
using engine::core::Rgba;
using engine::pathfinding::PathAgent;
using engine::render::Camera;
using engine::scene::SceneBase;
using engine::spatial::Transform;

constexpr Rgba kWhite{.r = 255, .g = 255, .b = 255, .a = 255};

// A headless platform that records each 2D draw as a short line: "text:<text>", "line", "circle", "rect".
class RecordingPlatform final : public engine::platform::HeadlessPlatform {
public:
	std::vector<std::string> draws;

	void DrawText(const std::string_view text, float, float, float, Rgba, int) override {
		draws.push_back("text:" + std::string{text});
	}
	void DrawLine(glm::vec2, glm::vec2, float, Rgba) override { draws.emplace_back("line"); }
	void DrawCircle(glm::vec2, float, Rgba) override { draws.emplace_back("circle"); }
	void DrawRect(Rect, Rgba) override { draws.emplace_back("rect"); }

	// Where `draw` was first recorded; draws.size() when never.
	[[nodiscard]] size_t IndexOf(const std::string_view draw) const {
		return static_cast<size_t>(std::ranges::find(draws, draw) - draws.begin());
	}
};

struct OverlaySceneTag {};

// A scene whose DrawUI pushes one text: the Lights scene's frame stats, say.
class OverlayScene final : public SceneBase {
public:
	void DrawUI(const flecs::world&, const engine::input::InputState&, engine::ui::UIDrawList& list) override {
		list.PushText("overlay", 16.0F, 14.0F, 20.0F, kWhite);
	}
};

// The full engine on a recording platform, with the pathfinding module, a camera at the origin looking down -Z, the
// path debug draw switched on, and OverlayScene active.
struct ListWorld {
	RecordingPlatform* platform{nullptr};
	std::unique_ptr<engine::EngineContext> ctx;

	ListWorld() {
		auto recording = std::make_unique<RecordingPlatform>();
		platform = recording.get();
		ctx = std::make_unique<engine::EngineContext>(std::move(recording));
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

// The old order, from when each drew straight to the platform: the scene overlay under every UI element (even one on
// a high layer), and the path debug overlay over all of it.
TEST(UiDrawList, SceneOverlayUiAndDebugOverlayReachThePlatformInLayerOrder) {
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

	const size_t overlay = w.platform->IndexOf("text:overlay");
	const size_t label = w.platform->IndexOf("text:label");
	const size_t line = w.platform->IndexOf("line");
	ASSERT_LT(overlay, w.platform->draws.size());
	ASSERT_LT(label, w.platform->draws.size());
	ASSERT_LT(line, w.platform->draws.size());
	EXPECT_LT(overlay, label);
	EXPECT_LT(label, line);
}

// The flush empties the list, so nothing pushed this Frame is drawn again the next.
TEST(UiDrawList, TheListIsEmptyAfterAFrame) {
	const ListWorld w;
	w.Step();
	w.platform->draws.clear();

	w.Step();

	EXPECT_EQ(std::ranges::count(w.platform->draws, "text:overlay"), 1);
	EXPECT_TRUE(w.World().get<engine::ui::UIDrawList>().commands.empty());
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

	auto& list = w.World().get_mut<engine::ui::UIDrawList>();
	list.PushRect({.x = 0, .y = 0, .w = 10, .h = 10}, kWhite);

	EXPECT_EQ(list.commands.front().layer, 50);
	EXPECT_EQ(list.commands.back().layer, 0);
}
