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

struct UiWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();

	UiWorld() { World().component<Marker>(); }

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void Step() const { engine::fixed_step::RunFrame(World(), 1.0F / 60.0F); }

	// A label under `parent`; `variant` gives it a different archetype from the other variants.
	flecs::entity MakeLabel(const flecs::entity parent, const std::string& text, const int variant = 0) const {
		auto e = World().entity().child_of(parent).set<UIRect>({{.x = 0, .y = 0, .w = 100, .h = 20}});
		e.set<Label>({.text = text});
		if (variant == 1) {
			e.set<UIElement>({});
		}
		else if (variant == 2) {
			e.add<Marker>();
		}
		return e;
	}

	flecs::entity MakePanel(const flecs::entity parent, const bool marked = false) const {
		auto e = World().entity().child_of(parent).set<UIRect>({{.x = 0, .y = 0, .w = 100, .h = 20}});
		e.set<Panel>({});
		if (marked) {
			e.add<Marker>();
		}
		return e;
	}

	// The canvas as "rect" and "text:<text>" entries, in paint order.
	[[nodiscard]] std::vector<std::string> Canvas() const {
		std::vector<std::string> draws;
		for (const auto& cmd : World().get<engine::render::RenderFrame>().canvas) {
			if (cmd.kind == engine::ui::UIDrawKind::Text) {
				draws.push_back("text:" + cmd.text);
			}
			else if (cmd.kind == engine::ui::UIDrawKind::Rect) {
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

TEST(UiChildOrder, MixedSiblingsPaintInTheOrderTheyWereMade) {
	const UiWorld w;
	const auto parent = w.World().entity().set<UIRect>({{.x = 0, .y = 0, .w = 400, .h = 400}});
	// The issue's mix, made 1 to 5: plain panel, label, panel with a tag, plain panel, label. By archetype they
	// would come back 1 4 2 5 3.
	w.MakePanel(parent);
	w.MakeLabel(parent, "1");
	w.MakePanel(parent, true);
	w.MakePanel(parent);
	w.MakeLabel(parent, "2");

	w.Step();

	const auto draws = w.Canvas();
	const auto text1 = std::ranges::find(draws, "text:1") - draws.begin();
	const auto text2 = std::ranges::find(draws, "text:2") - draws.begin();
	ASSERT_LT(text2, static_cast<std::ptrdiff_t>(draws.size()));
	ASSERT_LT(text1, text2);
	EXPECT_NE(std::find(draws.begin(), draws.begin() + text1, "rect"), draws.begin() + text1); // a panel under 1
	EXPECT_NE(std::find(draws.begin() + text1, draws.begin() + text2, "rect"), draws.begin() + text2); // between
}

TEST(UiChildOrder, AStackLaysOutMixedChildrenInTheOrderTheyWereMade) {
	const UiWorld w;
	const auto stack = w.World().entity().set<UIRect>({{.x = 0, .y = 0, .w = 200, .h = 400}});
	stack.set<Stack>({.spacing = 0.0F, .padding = 0.0F});
	const std::vector<flecs::entity> made{
		w.MakePanel(stack),
		w.MakeLabel(stack, "a"),
		w.MakePanel(stack, true),
		w.MakePanel(stack),
		w.MakeLabel(stack, "b"),
	};

	w.Step();

	for (size_t i = 1; i < made.size(); ++i) {
		EXPECT_GT(made[i].get<UIRect>().rect.y, made[i - 1].get<UIRect>().rect.y) << "child " << i;
	}
}

TEST(UiChildOrder, AParentThatGetsUIRectAfterItsFirstChildPaintsAllLaterChildrenInOrder) {
	const UiWorld w;
	const auto parent = w.World().entity();
	w.MakeLabel(parent, "1");
	parent.set<UIRect>({{.x = 0, .y = 0, .w = 400, .h = 400}});
	w.MakeLabel(parent, "2", 1);
	w.MakeLabel(parent, "3");
	w.MakeLabel(parent, "4", 2);
	w.MakeLabel(parent, "5", 1);

	w.Step();

	EXPECT_EQ(w.Texts(), "12345");
}

TEST(UiChildOrder, AnElementThatGainsAComponentKeepsItsPlace) {
	const UiWorld w;
	const auto parent = w.World().entity().set<UIRect>({{.x = 0, .y = 0, .w = 400, .h = 400}});
	w.MakeLabel(parent, "1");
	const auto second = w.MakeLabel(parent, "2");
	w.MakeLabel(parent, "3");
	second.add<Marker>();

	w.Step();

	EXPECT_EQ(w.Texts(), "123");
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
