#include <gtest/gtest.h>

#include <memory>
#include <string_view>

#include "engine/engine.hpp"

using engine::ui::BadgeCorner;
using engine::ui::BadgeStyle;
using engine::ui::Label;
using engine::ui::Panel;
using engine::ui::UIRect;

namespace {

// A headless world (1280 x 720 canvas) with UI systems run by hand.
struct UiWorld {
	std::unique_ptr<engine::EngineContext> ctx{
		std::make_unique<engine::EngineContext>(std::make_unique<engine::platform::HeadlessPlatform>())
	};

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	void RunSystem(const std::string_view name) const {
		flecs::entity found;
		World().query_builder<>().with(flecs::System).build().each([&](const flecs::entity e) {
			if (e.name() && std::string_view{e.name().c_str()} == name) {
				found = e;
			}
		});
		ASSERT_TRUE(found) << "no system named " << name;
		World().system(found).run();
	}

	[[nodiscard]] flecs::entity Icon() const {
		return World().entity("Icon").set<UIRect>({{.x = 100, .y = 200, .w = 64, .h = 64}});
	}
};

TEST(UiBadge, SitsInEachCornerOfItsParent) {
	const UiWorld w;
	const auto icon = w.Icon();
	const BadgeStyle style{.size = {20.0F, 10.0F}};
	const auto top_left = engine::ui::CreateBadge(w.World(), icon, BadgeCorner::TopLeft, "1", style);
	const auto top_right = engine::ui::CreateBadge(w.World(), icon, BadgeCorner::TopRight, "2", style);
	const auto bottom_left = engine::ui::CreateBadge(w.World(), icon, BadgeCorner::BottomLeft, "3", style);
	const auto bottom_right = engine::ui::CreateBadge(w.World(), icon, BadgeCorner::BottomRight, "4", style);

	w.RunSystem("UILayout");

	EXPECT_FLOAT_EQ(top_left.get<UIRect>().rect.x, 100.0F);
	EXPECT_FLOAT_EQ(top_left.get<UIRect>().rect.y, 200.0F);
	EXPECT_FLOAT_EQ(top_right.get<UIRect>().rect.x, 144.0F); // 164 - 20
	EXPECT_FLOAT_EQ(top_right.get<UIRect>().rect.y, 200.0F);
	EXPECT_FLOAT_EQ(bottom_left.get<UIRect>().rect.x, 100.0F);
	EXPECT_FLOAT_EQ(bottom_left.get<UIRect>().rect.y, 254.0F); // 264 - 10
	EXPECT_FLOAT_EQ(bottom_right.get<UIRect>().rect.x, 144.0F);
	EXPECT_FLOAT_EQ(bottom_right.get<UIRect>().rect.y, 254.0F);
	EXPECT_EQ(top_right.get<Label>().text, "2");
	EXPECT_TRUE(top_right.has<Panel>());
}

TEST(UiBadge, FollowsItsParentWhenTheParentMoves) {
	const UiWorld w;
	const auto icon = w.Icon();
	const auto badge = engine::ui::CreateBadge(w.World(), icon, BadgeCorner::TopRight, "x", {.size = {20.0F, 10.0F}});
	w.RunSystem("UILayout");

	icon.get_mut<UIRect>().rect.x = 300.0F;
	w.RunSystem("UILayout");

	EXPECT_FLOAT_EQ(badge.get<UIRect>().rect.x, 344.0F);
}

TEST(UiBadge, TextBindsToABlackboardValue) {
	const UiWorld w;
	const auto icon = w.Icon();
	auto bb = w.World().entity("State").set<engine::ai::Blackboard>({});
	bb.get_mut<engine::ai::Blackboard>().SetString("stack", "x3");
	const auto badge = engine::ui::CreateBadge(w.World(), icon, BadgeCorner::BottomRight);
	engine::ui::BindToBlackboard(badge, bb, "stack", engine::ui::BindMode::ToUI);

	w.RunSystem("UIDataBindingSync");
	EXPECT_EQ(badge.get<Label>().text, "x3");

	bb.get_mut<engine::ai::Blackboard>().SetString("stack", "x4");
	w.RunSystem("UIDataBindingSync");
	EXPECT_EQ(badge.get<Label>().text, "x4");
}

TEST(UiBadge, AuthoredInLevelJsonAsAChildOfTheIcon) {
	const UiWorld w;
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [
			{"name": "State"},
			{"name": "Icon", "components": {"ui_rect": [100, 200, 64, 64]},
			 "children": [
				{"name": "Count", "components": {
					"badge": {"corner": "bottom_left", "text": "5", "size": [20, 10], "offset": [2, 2], "color": [1, 2, 3, 255]},
					"data_binding": {"source": "blackboard", "key": "stack", "mode": "to_ui"}},
				 "refs": {"binding_source": "State"}}
			 ]}
		]})"
	);
	w.World().lookup("State").ensure<engine::ai::Blackboard>().SetString("stack", "9");

	w.RunSystem("UILayout");
	w.RunSystem("UIDataBindingSync");

	const auto count = w.World().lookup("Icon::Count");
	ASSERT_TRUE(count);
	EXPECT_FLOAT_EQ(count.get<UIRect>().rect.x, 102.0F);
	EXPECT_FLOAT_EQ(count.get<UIRect>().rect.y, 252.0F); // 264 - 2 - 10
	EXPECT_EQ(count.get<Panel>().color.b, 3);
	EXPECT_EQ(count.get<Label>().text, "9");
}

} // namespace
