#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <glm/glm.hpp>

#include "engine/engine.hpp"
#include "engine_world.hpp"

using engine::core::Rect;
using engine::core::Rgba;
using engine::ui::FitMode;
using engine::ui::Image;
using engine::ui::ImageTexture;
using engine::ui::UIDrawCommand;
using engine::ui::UIDrawKind;
using engine::ui::UIDrawList;

namespace {

constexpr Rgba kWhite{.r = 255, .g = 255, .b = 255, .a = 255};

void ExpectRect(const Rect actual, const Rect expected) {
	EXPECT_FLOAT_EQ(actual.x, expected.x);
	EXPECT_FLOAT_EQ(actual.y, expected.y);
	EXPECT_FLOAT_EQ(actual.w, expected.w);
	EXPECT_FLOAT_EQ(actual.h, expected.h);
}

struct UiWorld {
	std::unique_ptr<engine::EngineContext> ctx = std::make_unique<engine::EngineContext>();
	flecs::entity wide; // a 64 x 32 image Asset

	UiWorld() { wide = engine::assets::CreateImage(World(), 64, 32, std::vector<uint8_t>(64 * 32 * 4, 255)); }

	[[nodiscard]] flecs::world& World() const { return *ctx->GetWorld(); }

	// An Image element drawing the wide texture.
	flecs::entity Add(const char* name, const Rect rect, const Image& image) const {
		return World().entity(name).set<engine::ui::UIRect>({rect}).set<Image>(image).add<ImageTexture>(wide);
	}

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

	// The textured commands the build pass queued.
	std::vector<UIDrawCommand> Build(const UIDrawKind kind = UIDrawKind::TexturedRect) const {
		RunSystem("UIBuildDrawList");
		std::vector<UIDrawCommand> out;
		for (const auto& c : World().get<UIDrawList>().commands) {
			if (c.kind == kind) {
				out.push_back(c);
			}
		}
		return out;
	}
};

TEST(UiImage, StretchFillsTheRectWithTheWholeTexture) {
	const UiWorld w;
	w.Add("Icon", {.x = 10, .y = 20, .w = 100, .h = 100}, {.fit = FitMode::Stretch});

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	ExpectRect(cmds[0].rect, {.x = 10, .y = 20, .w = 100, .h = 100});
	ExpectRect(cmds[0].src, {.x = 0, .y = 0, .w = 64, .h = 32});
	EXPECT_EQ(cmds[0].texture, w.wide.id());
}

TEST(UiImage, FitLetterboxesKeepingTheAspectRatio) {
	const UiWorld w;
	w.Add("Icon", {.x = 10, .y = 20, .w = 100, .h = 100}, {.fit = FitMode::Fit});

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	// 64x32 scales by 100/64 to 100x50, centered vertically in the 100x100 rect.
	ExpectRect(cmds[0].rect, {.x = 10, .y = 45, .w = 100, .h = 50});
	ExpectRect(cmds[0].src, {.x = 0, .y = 0, .w = 64, .h = 32});
}

TEST(UiImage, FillCropsTheTextureKeepingTheAspectRatio) {
	const UiWorld w;
	w.Add("Icon", {.x = 10, .y = 20, .w = 100, .h = 100}, {.fit = FitMode::Fill});

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	ExpectRect(cmds[0].rect, {.x = 10, .y = 20, .w = 100, .h = 100});
	// The 100x100 rect shows a 32x32 square of the 64x32 texture, from its middle.
	ExpectRect(cmds[0].src, {.x = 16, .y = 0, .w = 32, .h = 32});
}

TEST(UiImage, TileRepeatsTheTextureAtOneTexelPerPixel) {
	const UiWorld w;
	w.Add("Icon", {.x = 0, .y = 0, .w = 150, .h = 90}, {.fit = FitMode::Tile});

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	ExpectRect(cmds[0].rect, {.x = 0, .y = 0, .w = 150, .h = 90});
	ExpectRect(cmds[0].src, {.x = 0, .y = 0, .w = 150, .h = 90});
}

TEST(UiImage, ASourceRectPicksAnAtlasIcon) {
	const UiWorld w;
	w.Add(
		"Icon",
		{.x = 0, .y = 0, .w = 64, .h = 64},
		{.fit = FitMode::Stretch, .source = {.x = 32, .y = 0, .w = 32, .h = 32}}
	);

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	ExpectRect(cmds[0].src, {.x = 32, .y = 0, .w = 32, .h = 32});
}

TEST(UiImage, FitUsesTheSourceRectsAspectRatioNotTheWholeTextures) {
	const UiWorld w;
	w.Add(
		"Icon",
		{.x = 0, .y = 0, .w = 80, .h = 40},
		{.fit = FitMode::Fit, .source = {.x = 0, .y = 0, .w = 32, .h = 32}}
	);

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	ExpectRect(cmds[0].rect, {.x = 20, .y = 0, .w = 40, .h = 40});
}

TEST(UiImage, TintModulatesTheTexture) {
	const UiWorld w;
	const Rgba red{.r = 255, .g = 40, .b = 40, .a = 128};
	w.Add("Icon", {.x = 0, .y = 0, .w = 10, .h = 10}, {.tint = red});

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	EXPECT_EQ(cmds[0].color.g, 40);
	EXPECT_EQ(cmds[0].color.a, 128);
}

TEST(UiImage, AnImageWithoutATextureDrawsNothing) {
	const UiWorld w;
	w.World().entity("Icon").set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 10, .h = 10}}).set<Image>({});

	EXPECT_TRUE(w.Build().empty());
}

TEST(UiImage, AnImageWhoseFileFailedToLoadDrawsNothing) {
	const UiWorld w;
	w.World()
		.entity("Icon")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 10, .h = 10}})
		.set<Image>({})
		.add<ImageTexture>(engine::assets::LoadTexture(w.World(), "missing/nothing.png"));

	EXPECT_TRUE(w.Build().empty());
}

TEST(UiImage, AnImageUnderAScrollRectIsOffsetByTheScrollAndClipped) {
	const UiWorld w;
	const auto scroll = w.World()
							.entity("Scroll")
							.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 100, .h = 100}})
							.set<engine::ui::ScrollRect>({.scroll = {0.0F, 30.0F}});
	w.Add("Icon", {.x = 5, .y = 50, .w = 20, .h = 20}, {}).child_of(scroll);

	w.RunSystem("UIBuildDrawList");
	const auto& commands = w.World().get<UIDrawList>().commands;

	int begin = -1;
	int image = -1;
	int end = -1;
	for (int i = 0; i < static_cast<int>(commands.size()); ++i) {
		switch (commands[static_cast<size_t>(i)].kind) {
		case UIDrawKind::BeginClip: begin = i; break;
		case UIDrawKind::TexturedRect: image = i; break;
		case UIDrawKind::EndClip: end = i; break;
		default: break;
		}
	}
	ASSERT_GE(begin, 0);
	ASSERT_GT(image, begin);
	ASSERT_GT(end, image);
	// The clip is the scroll viewport itself.
	ExpectRect(commands[static_cast<size_t>(begin)].rect, {.x = 0, .y = 0, .w = 100, .h = 100});
	ExpectRect(commands[static_cast<size_t>(image)].rect, {.x = 5, .y = 20, .w = 20, .h = 20});
}

TEST(UiImage, AnImageInsideAModalPaintsOnTheModalsLayer) {
	const UiWorld w;
	const auto modal = w.World()
						   .entity("Modal")
						   .set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 200, .h = 200}})
						   .set<engine::ui::UIElement>({.z_index = 50})
						   .set<engine::ui::Modal>({.open = true});
	w.Add("Icon", {.x = 5, .y = 5, .w = 20, .h = 20}, {}).child_of(modal);

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	EXPECT_EQ(cmds[0].layer, 50);
}

TEST(UiImage, ExistingPanelTexturesStillTileAtOneTexelPerPixel) {
	const UiWorld w;
	w.World()
		.entity("Backdrop")
		.set<engine::ui::UIRect>({{.x = 4, .y = 6, .w = 150, .h = 90}})
		.set<engine::ui::Panel>({})
		.add<engine::ui::PanelTexture>(w.wide);

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 1U);
	ExpectRect(cmds[0].rect, {.x = 4, .y = 6, .w = 150, .h = 90});
	ExpectRect(cmds[0].src, {.x = 0, .y = 0, .w = 150, .h = 90});
}

TEST(UiImage, TheFrameHandsTheRendererTheResolvedSourceAndDestination) {
	const UiWorld w;
	w.Add("Icon", {.x = 10, .y = 20, .w = 100, .h = 100}, {.fit = FitMode::Fit});

	w.RunSystem("UIBuildDrawList");
	w.RunSystem("UIExtractDrawList");

	const auto& canvas = w.World().get<engine::render::RenderFrame>().canvas;
	ASSERT_EQ(canvas.size(), 1U);
	EXPECT_EQ(canvas[0].kind, UIDrawKind::TexturedRect);
	EXPECT_EQ(canvas[0].texture, w.wide.id());
	ExpectRect(canvas[0].rect, {.x = 10, .y = 45, .w = 100, .h = 50});
	ExpectRect(canvas[0].src, {.x = 0, .y = 0, .w = 64, .h = 32});
	EXPECT_EQ(canvas[0].color.r, kWhite.r);
}

TEST(UiImage, AnImageAuthoredInLevelJsonLoadsItsFitSourceAndTint) {
	const UiWorld w;
	const char* level = R"({"entities": [{"name": "Crosshair", "components": {
		"ui_rect": [0, 0, 32, 32],
		"image": {"texture": "ui/atlas.png", "fit": "fill", "source": [32, 0, 32, 32], "tint": [255, 0, 0, 200]}
	}}]})";

	engine::level::LoadLevelFromSource(w.World(), level);

	const auto e = w.World().lookup("Crosshair");
	ASSERT_TRUE(e.is_valid());
	const auto& image = e.get<Image>();
	EXPECT_TRUE(engine::assets::PathOf<ImageTexture>(e).ends_with("ui/atlas.png"));
	EXPECT_EQ(image.fit, FitMode::Fill);
	ExpectRect(image.source, {.x = 32, .y = 0, .w = 32, .h = 32});
	EXPECT_EQ(image.tint.g, 0);
	EXPECT_EQ(image.tint.a, 200);
}

TEST(UiImage, AnUnknownFitNameInJsonKeepsTheDefault) {
	const UiWorld w;
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [{"name": "Icon", "components": {"ui_rect": [0, 0, 8, 8], "image": {"fit": "sideways"}}}]})"
	);

	EXPECT_EQ(w.World().lookup("Icon").get<Image>().fit, Image{}.fit);
}

// --- Scripts ---

struct TextureProbe {
	std::string image;
	std::string icon;
};

TEST(UiTextureScript, ScriptsPointAnElementsTexturesAtPathsAndReadThemBack) {
	test_support::EngineWorld w;
	const flecs::world& world = w.World();
	world.component<TextureProbe>().member(&TextureProbe::image, "image").member(&TextureProbe::icon, "icon");
	engine::scripting::RegisterComponentForScripts(world, world.component<TextureProbe>());
	const auto element = world.entity("Element").set<TextureProbe>({});
	const std::string source = R"(
		void Tick(Entity self, float dt) {
			TextureProbe@ p = self.GetTextureProbe();
			self.SetImageTexture("ui/atlas.png");
			self.SetButtonIcon("ui/icons.png");
			self.SetButtonIcon("");
			p.image = self.GetImageTexture();
			p.icon = self.GetButtonIcon();
		}
	)";
	world.entity().child_of(element).set<engine::scripting::ScriptComponent>({.inline_source = source});
	w.Step(3);

	const TextureProbe& probe = element.get<TextureProbe>();
	EXPECT_EQ(probe.image, "./ui/atlas.png");
	EXPECT_EQ(probe.icon, ""); // the empty path removed it
	EXPECT_TRUE(element.has<ImageTexture>(flecs::Wildcard));
	EXPECT_FALSE(element.has<engine::ui::ButtonIcon>(flecs::Wildcard));
}

TEST(UiNineSliceScript, ScriptsSetAPanelsAndAButtonsNineSlice) {
	test_support::EngineWorld w;
	const flecs::world& world = w.World();
	const auto element = world.entity("Element")
							 .set<engine::ui::Panel>({.nine_slice = {.left = 1.0F, .top = 2.0F}})
							 .set<engine::ui::Button>({});
	const std::string source = R"(
		void Tick(Entity self, float dt) {
			Panel@ panel = self.GetPanel();
			Button@ button = self.GetButton();
			button.nine_slice = panel.nine_slice;
			button.nine_slice.right = 3.0f;
			button.nine_slice.tile = true;
			panel.nine_slice.bottom = 4.0f;
		}
	)";
	world.entity().child_of(element).set<engine::scripting::ScriptComponent>({.inline_source = source});
	w.Step(1);

	const engine::ui::NineSlice& button = element.get<engine::ui::Button>().nine_slice;
	EXPECT_FLOAT_EQ(button.left, 1.0F);
	EXPECT_FLOAT_EQ(button.top, 2.0F);
	EXPECT_FLOAT_EQ(button.right, 3.0F);
	EXPECT_TRUE(button.tile);
	EXPECT_FLOAT_EQ(element.get<engine::ui::Panel>().nine_slice.bottom, 4.0F);
}

// --- Button icon ---

using engine::ui::Button;
using engine::ui::IconPlacement;

TEST(UiButtonIcon, AButtonWithoutAnIconDrawsOnlyItsLabel) {
	const UiWorld w;
	w.World().entity("B").set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 120, .h = 40}}).set<Button>({.label = "Go"});

	EXPECT_TRUE(w.Build().empty());
	EXPECT_EQ(w.Build(UIDrawKind::Text).size(), 1U);
}

TEST(UiButtonIcon, AnIconBesideTheLabelDrawsBothWithTheIconLeftOfTheText) {
	const UiWorld w;
	// A font whose every glyph advances half the size: "Go" at the button's 22 is 2 x 11 + 0.02 x 22 = 22.44 wide.
	engine::font::FontMetrics half;
	half.advances.assign(engine::font::kLastCodepoint + 1, 0.0F);
	for (const char32_t c : engine::font::kMeasuredCodepoints) {
		half.advances[c] = 0.5F;
	}
	const flecs::entity font = engine::assets::NewRuntimeAsset(w.World(), engine::assets::AssetType::Font)
								   .set<engine::font::FontMetrics>(half);
	w.World()
		.entity("B")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 120, .h = 40}})
		.set<Button>({.label = "Go", .icon = {.fit = FitMode::Fit}})
		.add<engine::ui::ButtonIcon>(w.wide)
		.add<engine::font::UseFont>(font);

	const auto icons = w.Build();
	const auto texts = w.Build(UIDrawKind::Text);

	ASSERT_EQ(icons.size(), 1U);
	ASSERT_EQ(texts.size(), 1U);
	// Content is 28 high (40 less 6 padding a side); icon 28 + gap 6 + text 22.44 = 56.44 wide, centered in 120.
	// Fit letterboxes the 2:1 texture into the 28 square: 28 x 14, centered vertically.
	ExpectRect(icons[0].rect, {.x = 31.78F, .y = 13, .w = 28, .h = 14});
	EXPECT_FLOAT_EQ(texts[0].p0.x, 31.78F + 28.0F + 6.0F);
}

TEST(UiButtonIcon, AnIconOnlyButtonDrawsNoLabel) {
	const UiWorld w;
	w.World()
		.entity("B")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 40, .h = 40}})
		.set<Button>({.label = "Go", .icon = {.fit = FitMode::Stretch}, .icon_placement = IconPlacement::IconOnly})
		.add<engine::ui::ButtonIcon>(w.wide);

	const auto icons = w.Build();

	ASSERT_EQ(icons.size(), 1U);
	ExpectRect(icons[0].rect, {.x = 6, .y = 6, .w = 28, .h = 28});
	EXPECT_TRUE(w.Build(UIDrawKind::Text).empty());
}

TEST(UiButtonIcon, TheIconHonorsSourceRectAndTint) {
	const UiWorld w;
	w.World()
		.entity("B")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 40, .h = 40}})
		.set<Button>(
			{.icon =
				 {.fit = FitMode::Stretch,
				  .source = {.x = 32, .y = 0, .w = 32, .h = 32},
				  .tint = {.r = 255, .g = 0, .b = 0, .a = 255}},
			 .icon_placement = IconPlacement::IconOnly}
		)
		.add<engine::ui::ButtonIcon>(w.wide);

	const auto icons = w.Build();

	ASSERT_EQ(icons.size(), 1U);
	ExpectRect(icons[0].src, {.x = 32, .y = 0, .w = 32, .h = 32});
	EXPECT_EQ(icons[0].color.g, 0);
}

TEST(UiButtonIcon, AnIconAuthoredInLevelJsonLoads) {
	const UiWorld w;
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [{"name": "B", "components": {"ui_rect": [0, 0, 40, 40], "button": {
			"label": "Go", "icon_placement": "icon_only",
			"icon": {"texture": "ui/atlas.png", "fit": "fit", "source": [0, 0, 16, 16], "tint": [255, 0, 0, 255]}
		}}}]})"
	);

	const auto& b = w.World().lookup("B").get<Button>();
	EXPECT_TRUE(engine::assets::PathOf<engine::ui::ButtonIcon>(w.World().lookup("B")).ends_with("ui/atlas.png"));
	EXPECT_EQ(b.icon.fit, FitMode::Fit);
	ExpectRect(b.icon.source, {.x = 0, .y = 0, .w = 16, .h = 16});
	EXPECT_EQ(b.icon.tint.g, 0);
	EXPECT_EQ(b.icon_placement, IconPlacement::IconOnly);
}

// --- Nine-slice ---

using engine::ui::ForEachNineSliceRect;
using engine::ui::ImageRects;
using engine::ui::NineSlice;
using engine::ui::Panel;

std::vector<ImageRects> Slice(const NineSlice& nine, const Rect dest) {
	std::vector<ImageRects> out;
	ForEachNineSliceRect(nine, dest, {64.0F, 32.0F}, [&](const ImageRects& r) { out.push_back(r); });
	return out;
}

TEST(UiNineSlice, CornersKeepNativeSizeAtAnyTargetSize) {
	const NineSlice nine{.left = 8, .top = 4, .right = 12, .bottom = 6};
	for (const float size : {100.0F, 300.0F}) {
		const auto pieces = Slice(nine, {.x = 10, .y = 20, .w = size, .h = size});

		ASSERT_EQ(pieces.size(), 9U);
		ExpectRect(pieces[0].dest, {.x = 10, .y = 20, .w = 8, .h = 4});
		ExpectRect(pieces[0].src, {.x = 0, .y = 0, .w = 8, .h = 4});
		ExpectRect(pieces[2].dest, {.x = 10 + size - 12, .y = 20, .w = 12, .h = 4});
		ExpectRect(pieces[2].src, {.x = 52, .y = 0, .w = 12, .h = 4});
		ExpectRect(pieces[6].dest, {.x = 10, .y = 20 + size - 6, .w = 8, .h = 6});
		ExpectRect(pieces[8].dest, {.x = 10 + size - 12, .y = 20 + size - 6, .w = 12, .h = 6});
		// The center stretches over the rest.
		ExpectRect(pieces[4].dest, {.x = 18, .y = 24, .w = size - 20, .h = size - 10});
		ExpectRect(pieces[4].src, {.x = 8, .y = 4, .w = 44, .h = 22});
	}
}

TEST(UiNineSlice, ATargetSmallerThanTheInsetsShrinksTheCornersWithoutNegativeSizes) {
	const NineSlice nine{.left = 16, .top = 8, .right = 16, .bottom = 8};
	const auto pieces = Slice(nine, {.x = 0, .y = 0, .w = 10, .h = 4});

	// Only the four corners remain: the edges and center have no room.
	ASSERT_EQ(pieces.size(), 4U);
	float covered = 0.0F;
	for (const auto& p : pieces) {
		EXPECT_GT(p.dest.w, 0.0F);
		EXPECT_GT(p.dest.h, 0.0F);
		EXPECT_GE(p.dest.x, 0.0F);
		EXPECT_LE(p.dest.x + p.dest.w, 10.0F + 0.001F);
		EXPECT_LE(p.dest.y + p.dest.h, 4.0F + 0.001F);
		covered += p.dest.w * p.dest.h;
	}
	EXPECT_NEAR(covered, 40.0F, 0.001F);
	EXPECT_TRUE(Slice(nine, {.x = 0, .y = 0, .w = 0, .h = 5}).empty());
}

TEST(UiNineSlice, InsetsLargerThanTheTextureAreShrunk) {
	const NineSlice nine{.left = 50, .top = 0, .right = 50, .bottom = 0};
	const auto pieces = Slice(nine, {.x = 0, .y = 0, .w = 200, .h = 40});

	ASSERT_EQ(pieces.size(), 2U);
	ExpectRect(pieces[0].src, {.x = 0, .y = 0, .w = 32, .h = 32});
	ExpectRect(pieces[1].src, {.x = 32, .y = 0, .w = 32, .h = 32});
}

TEST(UiNineSlice, TileRepeatsTheEdgesAndCropsTheLastRepeat) {
	const NineSlice nine{.left = 8, .top = 8, .right = 8, .bottom = 8, .tile = true};
	const auto pieces = Slice(nine, {.x = 0, .y = 0, .w = 16 + 100, .h = 16});

	// Corners: 4; the top and bottom edges (48 texels wide) each repeat 3 times over 100 px (48, 48, 4).
	// Center and the side edges have no height left.
	ASSERT_EQ(pieces.size(), 10U);
	const auto& last_top = pieces[3];
	ExpectRect(last_top.dest, {.x = 8 + 96, .y = 0, .w = 4, .h = 8});
	ExpectRect(last_top.src, {.x = 8, .y = 0, .w = 4, .h = 8});
}

TEST(UiNineSlice, APanelWithInsetsDrawsNinePiecesAndWithoutDrawsOne) {
	const UiWorld w;
	w.World()
		.entity("Framed")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 200, .h = 100}})
		.set<Panel>({.nine_slice = {.left = 8, .top = 8, .right = 8, .bottom = 8}})
		.add<engine::ui::PanelTexture>(w.wide);
	w.World()
		.entity("Plain")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 200, .h = 100}})
		.set<Panel>({})
		.add<engine::ui::PanelTexture>(w.wide);

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 10U);
}

TEST(UiNineSlice, AButtonWithInsetsKeepsItsHoverTintOnEveryPiece) {
	const UiWorld w;
	w.World()
		.entity("B")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 120, .h = 40}})
		.set<Button>({.nine_slice = {.left = 8, .top = 8, .right = 8, .bottom = 8}})
		.add<engine::ui::ButtonTexture>(w.wide);

	const auto cmds = w.Build();

	ASSERT_EQ(cmds.size(), 9U);
	for (const auto& c : cmds) {
		EXPECT_EQ(c.color.r, 225);
	}
}

TEST(UiNineSlice, InsetsAuthoredInLevelJsonLoad) {
	const UiWorld w;
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [
			{"name": "P", "components": {"ui_rect": [0, 0, 80, 80],
				"panel": {"texture": "ui/frame.png", "nine_slice": [4, 5, 6, 7]}}},
			{"name": "B", "components": {"ui_rect": [0, 0, 80, 30],
				"button": {"texture": "ui/btn.png", "nine_slice": {"left": 3, "top": 3, "right": 3, "bottom": 3, "tile": true}}}}
		]})"
	);

	EXPECT_TRUE(engine::assets::PathOf<engine::ui::PanelTexture>(w.World().lookup("P")).ends_with("ui/frame.png"));
	EXPECT_TRUE(engine::assets::PathOf<engine::ui::ButtonTexture>(w.World().lookup("B")).ends_with("ui/btn.png"));
	const auto& n = w.World().lookup("P").get<Panel>().nine_slice;
	EXPECT_FLOAT_EQ(n.left, 4.0F);
	EXPECT_FLOAT_EQ(n.top, 5.0F);
	EXPECT_FLOAT_EQ(n.right, 6.0F);
	EXPECT_FLOAT_EQ(n.bottom, 7.0F);
	EXPECT_FALSE(n.tile);
	const auto& bn = w.World().lookup("B").get<Button>().nine_slice;
	EXPECT_TRUE(bn.Active());
	EXPECT_TRUE(bn.tile);
}

// ── Fill overlay ─────────────────────────────────────────────────────────────────────────────────────────────

constexpr Rect kFillRect{.x = 10, .y = 20, .w = 100, .h = 80};

// The solid rects the build pass queued, in order. An unfilled Image queues none.
std::vector<UIDrawCommand> Overlays(const UiWorld& w) { return w.Build(UIDrawKind::Rect); }

TEST(UiImageFill, VerticalOverlayCoversTheTopUnfilledPart) {
	const UiWorld w;
	w.Add("Icon", kFillRect, {.fill = 0.25F, .fill_mode = engine::ui::FillMode::Vertical});

	const auto overlays = Overlays(w);

	ASSERT_EQ(overlays.size(), 1U);
	// 75% unfilled: the top 60 of the 80 pixels.
	ExpectRect(overlays[0].rect, {.x = 10, .y = 20, .w = 100, .h = 60});
	EXPECT_EQ(overlays[0].color.a, 160);
}

TEST(UiImageFill, HorizontalOverlayCoversTheRightUnfilledPart) {
	const UiWorld w;
	w.Add(
		"Icon",
		kFillRect,
		{.fill = 0.4F, .fill_mode = engine::ui::FillMode::Horizontal, .overlay_color = {.r = 1, .g = 2, .b = 3, .a = 4}}
	);

	const auto overlays = Overlays(w);

	ASSERT_EQ(overlays.size(), 1U);
	// 60% unfilled: the right 60 of the 100 pixels.
	ExpectRect(overlays[0].rect, {.x = 50, .y = 20, .w = 60, .h = 80});
	EXPECT_EQ(overlays[0].color.r, 1);
	EXPECT_EQ(overlays[0].color.a, 4);
}

// The area the queued Triangle commands cover (they fan from the center, so they never overlap).
float TriangleArea(const std::vector<UIDrawCommand>& tris) {
	float area = 0.0F;
	for (const auto& t : tris) {
		const glm::vec2 a = t.p1 - t.p0;
		const glm::vec2 b = t.p2 - t.p0;
		area += std::abs(a.x * b.y - a.y * b.x) / 2.0F;
	}
	return area;
}

TEST(UiImageFill, RadialOverlayAtHalfCoversTheLeftHalfSweptFromTheTop) {
	const UiWorld w;
	w.Add("Icon", kFillRect, {.fill = 0.5F, .fill_mode = engine::ui::FillMode::Radial});

	const auto tris = w.Build(UIDrawKind::Triangle);

	EXPECT_TRUE(Overlays(w).empty());
	ASSERT_EQ(tris.size(), 3U);
	// 50% filled: the clockwise sweep has covered the right half, so the overlay is the left half (50 x 80).
	EXPECT_NEAR(TriangleArea(tris), 50.0F * 80.0F, 0.5F);
	EXPECT_EQ(tris[0].color.a, 160);
	// Every triangle fans from the rect's center (60, 60).
	for (const auto& t : tris) {
		EXPECT_FLOAT_EQ(t.p0.x, 60.0F);
		EXPECT_FLOAT_EQ(t.p0.y, 60.0F);
	}
}

TEST(UiImageFill, RadialOverlayAtEmptyCoversTheWholeImageAndFullDrawsNothing) {
	const UiWorld empty;
	empty.Add("Icon", kFillRect, {.fill = 0.0F, .fill_mode = engine::ui::FillMode::Radial});
	const auto all = empty.Build(UIDrawKind::Triangle);
	EXPECT_EQ(all.size(), 5U);
	EXPECT_NEAR(TriangleArea(all), 100.0F * 80.0F, 0.5F);

	const UiWorld full;
	full.Add("Icon", kFillRect, {.fill = 1.0F, .fill_mode = engine::ui::FillMode::Radial});
	EXPECT_TRUE(full.Build(UIDrawKind::Triangle).empty());
}

TEST(UiImageFill, RadialOverlayAreaShrinksAsTheFillGrows) {
	// A quarter fill leaves the three quarters of a square sweep that are not top-right; the area is exact for a square.
	const UiWorld quarter;
	quarter.Add(
		"Icon",
		{.x = 0, .y = 0, .w = 100, .h = 100},
		{.fill = 0.25F, .fill_mode = engine::ui::FillMode::Radial}
	);
	EXPECT_NEAR(TriangleArea(quarter.Build(UIDrawKind::Triangle)), 7500.0F, 0.5F);

	const UiWorld eighth;
	eighth.Add(
		"Icon",
		{.x = 0, .y = 0, .w = 100, .h = 100},
		{.fill = 0.125F, .fill_mode = engine::ui::FillMode::Radial}
	);
	EXPECT_NEAR(TriangleArea(eighth.Build(UIDrawKind::Triangle)), 8750.0F, 0.5F);
}

TEST(UiImageFill, RadialFillBindsToABlackboardValue) {
	const UiWorld w;
	auto bb = w.World().entity("RadialState").set<engine::core::Blackboard>({});
	bb.get_mut<engine::core::Blackboard>().SetFloat("charge", 0.5F);
	const auto icon = w.Add("Icon", kFillRect, {.fill_mode = engine::ui::FillMode::Radial});
	engine::ui::BindToBlackboard(icon, bb, "charge", engine::ui::BindMode::ToUI);
	w.RunSystem("UIDataBindingSync");

	EXPECT_NEAR(TriangleArea(w.Build(UIDrawKind::Triangle)), 50.0F * 80.0F, 0.5F);
}

TEST(UiImageFill, EmptyFillCoversTheWholeImageAndFullFillDrawsNoOverlay) {
	const UiWorld w;
	w.Add("Empty", kFillRect, {.fill = 0.0F});
	const auto empty = Overlays(w);
	ASSERT_EQ(empty.size(), 1U);
	ExpectRect(empty[0].rect, kFillRect);

	const UiWorld full;
	full.Add("Full", kFillRect, {.fill = 1.0F});
	EXPECT_TRUE(Overlays(full).empty());
}

TEST(UiImageFill, ValuesOutsideZeroToOneAreClamped) {
	const UiWorld low;
	low.Add("Low", kFillRect, {.fill = -3.0F});
	const auto below = Overlays(low);
	ASSERT_EQ(below.size(), 1U);
	ExpectRect(below[0].rect, kFillRect);

	const UiWorld high;
	high.Add("High", kFillRect, {.fill = 7.0F});
	EXPECT_TRUE(Overlays(high).empty());
}

TEST(UiImageFill, TheOverlayFollowsTheFittedImageRect) {
	const UiWorld w;
	w.Add("Icon", {.x = 10, .y = 20, .w = 100, .h = 100}, {.fit = FitMode::Fit, .fill = 0.5F});

	const auto overlays = Overlays(w);

	ASSERT_EQ(overlays.size(), 1U);
	// The letterboxed image is 100x50 at y=45; the overlay covers the top half of that, not of the element.
	ExpectRect(overlays[0].rect, {.x = 10, .y = 45, .w = 100, .h = 25});
}

TEST(UiImageFill, ADefaultImageDrawsNoOverlay) {
	const UiWorld w;
	w.Add("Icon", kFillRect, {});

	EXPECT_TRUE(Overlays(w).empty());
}

TEST(UiImageFill, BindsToABlackboardValue) {
	const UiWorld w;
	auto bb = w.World().entity("State").set<engine::core::Blackboard>({});
	bb.get_mut<engine::core::Blackboard>().SetFloat("charge", 0.5F);
	const auto icon = w.Add("Icon", kFillRect, {});
	engine::ui::BindToBlackboard(icon, bb, "charge", engine::ui::BindMode::ToUI);

	w.RunSystem("UIDataBindingSync");
	EXPECT_FLOAT_EQ(icon.get<Image>().fill, 0.5F);

	bb.get_mut<engine::core::Blackboard>().SetFloat("charge", 0.9F);
	w.RunSystem("UIDataBindingSync");
	EXPECT_FLOAT_EQ(icon.get<Image>().fill, 0.9F);
}

TEST(UiImageFill, ACooldownDrivesTheFillWithNoGameSystem) {
	const UiWorld w;
	const auto ability =
		w.World().entity("Ability").set<engine::timer::Cooldown>({.remaining = 1.0F, .duration = 4.0F});
	const auto icon = w.Add("Icon", kFillRect, {});
	engine::ui::BindToEntityField(
		icon,
		ability,
		w.World().component<engine::timer::Cooldown>(),
		"progress",
		engine::ui::BindMode::ToUI
	);

	w.RunSystem("CooldownAdvance");
	w.RunSystem("UIDataBindingSync");

	// 1 of 4 seconds left: 75% elapsed, so the overlay covers the top quarter.
	EXPECT_NEAR(icon.get<Image>().fill, 0.75F, 0.01F);
	const auto overlays = Overlays(w);
	ASSERT_EQ(overlays.size(), 1U);
	EXPECT_NEAR(overlays[0].rect.h, 20.0F, 1.0F);
}

TEST(UiImageFill, FillAuthoredInLevelJsonLoads) {
	const UiWorld w;
	engine::level::LoadLevelFromSource(
		w.World(),
		R"({"entities": [
			{"name": "I", "components": {"ui_rect": [0, 0, 40, 40],
				"image": {"texture": "ui/icon.png", "fill": 0.3, "fill_mode": "horizontal", "overlay_color": [10, 20, 30, 40]}}}
		]})"
	);

	const auto& image = w.World().lookup("I").get<Image>();
	EXPECT_FLOAT_EQ(image.fill, 0.3F);
	EXPECT_EQ(image.fill_mode, engine::ui::FillMode::Horizontal);
	EXPECT_EQ(image.overlay_color.g, 20);
}

} // namespace
