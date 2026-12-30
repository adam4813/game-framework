#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"

// UI siblings paint and stack in the order they were made, whatever mix of components each carries. Flecs groups
// children() by archetype unless the parent is ordered, so UIRect brings flecs::OrderedChildren with it.
namespace {

using engine::core::Rect;
using engine::ui::Label;
using engine::ui::Panel;
using engine::ui::Stack;
using engine::ui::UIElement;
using engine::ui::UIRect;

struct Marker {};

// What else an element carries, so siblings land in different archetypes.
enum class Extra { None, Element, Marker };

struct UiWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();

	UiWorld() { World().component<Marker>(); }

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void Step() const { engine::fixed_step::RunFrame(World(), 1.0F / 60.0F); }

	flecs::entity
	MakeLabel(const flecs::entity parent, const std::string& text, const Extra extra = Extra::None) const {
		const auto e = World().entity().child_of(parent).set<UIRect>({{.x = 0, .y = 0, .w = 100, .h = 20}});
		e.set<Label>({.text = text});
		Add(e, extra);
		return e;
	}

	flecs::entity MakePanel(const flecs::entity parent, const Extra extra = Extra::None) const {
		const auto e = World().entity().child_of(parent).set<UIRect>({{.x = 0, .y = 0, .w = 100, .h = 20}});
		e.set<Panel>({});
		Add(e, extra);
		return e;
	}

	static void Add(const flecs::entity e, const Extra extra) {
		if (extra == Extra::Element) {
			e.set<UIElement>({});
		}
		else if (extra == Extra::Marker) {
			e.add<Marker>();
		}
	}

	// The canvas as "rect" and "text:<text>" entries in paint order, with each run of rects as one (a panel may
	// draw a fill and a border).
	[[nodiscard]] std::vector<std::string> Canvas() const {
		std::vector<std::string> draws;
		for (const auto& cmd : World().get<engine::render::RenderFrame>().canvas) {
			if (cmd.kind == engine::draw2d::DrawKind::Text) {
				draws.push_back("text:" + cmd.text);
			}
			else if (cmd.kind == engine::draw2d::DrawKind::Rect && (draws.empty() || draws.back() != "rect")) {
				draws.emplace_back("rect");
			}
		}
		return draws;
	}

	// Just the label texts, in paint order.
	[[nodiscard]] std::string Texts() const {
		std::string out;
		for (const auto& d : Canvas()) {
			if (d.starts_with("text:")) {
				out += d.substr(5);
			}
		}
		return out;
	}
};

using Draws = std::vector<std::string>;

TEST(UiChildOrder, MixedSiblingsPaintInTheOrderTheyWereMade) {
	const UiWorld w;
	const auto parent = w.World().entity().set<UIRect>({{.x = 0, .y = 0, .w = 400, .h = 400}});
	// The issue's mix, made 1 to 5: plain panel, label, panel with a tag, plain panel, label. By archetype they
	// would come back 1 4 2 5 3, painting both plain panels first and both labels together.
	w.MakePanel(parent);
	w.MakeLabel(parent, "1");
	w.MakePanel(parent, Extra::Marker);
	w.MakePanel(parent);
	w.MakeLabel(parent, "2");

	w.Step();

	EXPECT_EQ(w.Canvas(), (Draws{"rect", "text:1", "rect", "text:2"}));
}

TEST(UiChildOrder, AStackLaysOutMixedChildrenInTheOrderTheyWereMade) {
	const UiWorld w;
	const auto stack = w.World().entity().set<UIRect>({{.x = 0, .y = 0, .w = 200, .h = 400}});
	stack.set<Stack>({.spacing = 0.0F, .padding = 0.0F});
	const std::vector<flecs::entity> made{
		w.MakePanel(stack),
		w.MakeLabel(stack, "a"),
		w.MakePanel(stack, Extra::Marker),
		w.MakePanel(stack),
		w.MakeLabel(stack, "b"),
	};

	w.Step();

	for (size_t i = 1; i < made.size(); ++i) {
		EXPECT_GT(made[i].get<UIRect>().rect.y, made[i - 1].get<UIRect>().rect.y) << "child " << i;
	}
}

TEST(UiChildOrder, AParentThatGetsUIRectLateStillPaintsEveryChildAndTheLaterOnesInOrder) {
	const UiWorld w;
	const auto parent = w.World().entity();
	w.MakeLabel(parent, "a");
	w.MakeLabel(parent, "b", Extra::Element);
	parent.set<UIRect>({{.x = 0, .y = 0, .w = 400, .h = 400}});
	w.MakeLabel(parent, "1", Extra::Marker);
	w.MakeLabel(parent, "2");
	w.MakeLabel(parent, "3", Extra::Element);
	w.MakePanel(parent);
	w.MakeLabel(parent, "4");

	w.Step();

	// The two made before UIRect keep archetype order among themselves, so only the later ones are pinned.
	const std::string texts = w.Texts();
	EXPECT_EQ(texts.size(), 6U) << texts; // none dropped
	EXPECT_NE(texts.find('a'), std::string::npos);
	EXPECT_NE(texts.find('b'), std::string::npos);
	std::string later = texts;
	std::erase_if(later, [](const char c) { return c == 'a' || c == 'b'; });
	EXPECT_EQ(later, "1234");
}

TEST(UiChildOrder, AnElementThatChangesArchetypeKeepsItsPlace) {
	const UiWorld w;
	const auto parent = w.World().entity().set<UIRect>({{.x = 0, .y = 0, .w = 400, .h = 400}});
	w.MakeLabel(parent, "1");
	const auto panel = w.MakePanel(parent);
	w.MakeLabel(parent, "2");
	panel.add<Marker>().set<UIElement>({}); // moves it to a new archetype after its siblings were made

	w.Step();

	EXPECT_EQ(w.Canvas(), (Draws{"text:1", "rect", "text:2"}));
}

TEST(UiChildOrder, ZIndexStillBeatsSiblingOrder) {
	const UiWorld w;
	const auto parent = w.World().entity().set<UIRect>({{.x = 0, .y = 0, .w = 400, .h = 400}});
	w.MakeLabel(parent, "1").set<UIElement>({.z_index = 5});
	w.MakeLabel(parent, "2");
	w.MakeLabel(parent, "3").set<UIElement>({.z_index = 5});

	w.Step();

	EXPECT_EQ(w.Texts(), "213"); // z 0 first; the two z 5 siblings keep the order they were made in
}

} // namespace
