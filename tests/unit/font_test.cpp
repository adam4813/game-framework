// The CPU font module: font Assets hold their metrics, read with stb_truetype, so MeasureText gives real widths in a
// headless world, per font, and the UI lays text out with them.

#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "engine/engine.hpp"
#include "engine_world.hpp"
#include "temp_directory.hpp"

using engine::font::DefaultFontOf;
using engine::font::FontMetrics;
using engine::font::FontOf;
using engine::font::LoadFont;
using engine::font::MeasureText;
using engine::font::SetDefaultFont;
using engine::font::UseFont;

namespace {

// Writes the engine's own font to a new file, so a test loads a real font by path without a committed asset.
std::filesystem::path WriteEngineFont() {
	static std::atomic<int> counter{0};
	static const test_support::TempDirectory dir{"font_test"};
	std::filesystem::create_directories(dir.Path());
	const auto path = dir.Path() / (std::to_string(counter++) + "_inter.ttf");
	const auto bytes = engine::font::EngineFontFile();
	std::ofstream file(path, std::ios::binary);
	file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
	return path;
}

// Metrics where every measured codepoint advances by `advance` x size.
FontMetrics Monospace(const float advance) {
	FontMetrics metrics;
	metrics.advances.assign(engine::font::kLastCodepoint + 1, 0.0F);
	for (const char32_t c : engine::font::kMeasuredCodepoints) {
		metrics.advances[c] = advance;
	}
	return metrics;
}

} // namespace

TEST(Font, AHeadlessWorldMeasuresRealWidthsWithTheDefaultFont) {
	const test_support::EngineWorld w;
	const float hello = MeasureText(w.World(), {}, "Hello", 20.0F);

	EXPECT_GT(hello, 20.0F);
	EXPECT_LT(hello, 100.0F);
	EXPECT_GT(MeasureText(w.World(), {}, "Hello, world", 20.0F), hello);
	EXPECT_FLOAT_EQ(MeasureText(w.World(), {}, "", 20.0F), 0.0F);
}

TEST(Font, WidthsAreDeterministicAndScaleWithSize) {
	const test_support::EngineWorld a;
	const test_support::EngineWorld b;
	const float small = MeasureText(a.World(), {}, "Wide glyphs: WWW", 10.0F);

	EXPECT_FLOAT_EQ(MeasureText(b.World(), {}, "Wide glyphs: WWW", 10.0F), small);
	EXPECT_FLOAT_EQ(MeasureText(a.World(), {}, "Wide glyphs: WWW", 30.0F), small * 3.0F);
	EXPECT_GT(MeasureText(a.World(), {}, "WWW", 10.0F), MeasureText(a.World(), {}, "iii", 10.0F));
}

TEST(Font, GlyphsAdvanceAndSpaceAsTheDrawingSideDoes) {
	const FontMetrics metrics = Monospace(0.5F);

	// Three glyphs at 0.5 x 20, and two gaps of 0.02 x 20.
	EXPECT_FLOAT_EQ(MeasureText(metrics, "abc", 20.0F), 30.0F + 0.8F);
	EXPECT_FLOAT_EQ(MeasureText(metrics, "a", 20.0F), 10.0F);
}

TEST(Font, TheWidestLineIsTheWidth) {
	const FontMetrics metrics = Monospace(0.5F);

	EXPECT_FLOAT_EQ(MeasureText(metrics, "ab\nabcd\nabc", 10.0F), MeasureText(metrics, "abcd", 10.0F));
}

TEST(Font, TextIsUtf8AndUnmeasuredCodepointsMeasureAsAQuestionMark) {
	FontMetrics metrics = Monospace(0.5F);
	metrics.advances[0xE9] = 0.25F; // é
	metrics.advances['?'] = 0.75F;

	EXPECT_FLOAT_EQ(MeasureText(metrics, "\xC3\xA9", 10.0F), 2.5F);         // é, two bytes
	EXPECT_FLOAT_EQ(MeasureText(metrics, "\xE2\x82\xAC", 10.0F), 7.5F);     // €, past Latin-1
	EXPECT_FLOAT_EQ(MeasureText(metrics, "\xF0\x9F\x99\x82", 10.0F), 7.5F); // an emoji, four bytes
}

// --- Text layout: where each glyph draws, so drawn text equals measured text ---

TEST(FontLayout, AKernedPairDrawsCloserAndMeasuresNarrower) {
	FontMetrics metrics = Monospace(0.5F);
	metrics.kerning[engine::font::KerningPair(U'A', U'V')] = -0.1F;
	std::vector<engine::font::PlacedGlyph> glyphs;

	engine::font::LayoutText(metrics, "AVA", 10.0F, glyphs);

	// A at 0; V at 5 (A's advance) - 1 (the pair's kerning) + 0.2 (spacing); the second A at 4.2 + 5 + 0.2, unkerned.
	ASSERT_EQ(glyphs.size(), 3U);
	EXPECT_FLOAT_EQ(glyphs[0].x, 0.0F);
	EXPECT_FLOAT_EQ(glyphs[1].x, 4.2F);
	EXPECT_FLOAT_EQ(glyphs[2].x, 9.4F);
	EXPECT_EQ(glyphs[1].codepoint, U'V');
	EXPECT_FLOAT_EQ(MeasureText(metrics, "AVA", 10.0F), 14.4F);
}

TEST(FontLayout, EachLineStartsAtTheLeftEdgeOneLineHeightDown) {
	const FontMetrics metrics = Monospace(0.5F);
	std::vector<engine::font::PlacedGlyph> glyphs;

	engine::font::LayoutText(metrics, "ab\n\nc", 20.0F, glyphs);

	// A line is the size plus 2 pixels of line spacing tall; an empty line still takes its height.
	ASSERT_EQ(glyphs.size(), 3U);
	EXPECT_FLOAT_EQ(glyphs[1].y, 0.0F);
	EXPECT_FLOAT_EQ(glyphs[2].x, 0.0F);
	EXPECT_FLOAT_EQ(glyphs[2].y, 44.0F);
}

TEST(FontLayout, UnmeasuredCodepointsDrawAsAQuestionMark) {
	const FontMetrics metrics = Monospace(0.5F);
	std::vector<engine::font::PlacedGlyph> glyphs;

	engine::font::LayoutText(metrics, "a\xE2\x82\xAC", 10.0F, glyphs); // a€

	ASSERT_EQ(glyphs.size(), 2U);
	EXPECT_EQ(glyphs[1].codepoint, U'?');
}

TEST(FontLayout, EveryLineEndsWhereMeasureTextSaysItDoes) {
	const test_support::EngineWorld w;
	const flecs::world& world = w.World();
	const auto& metrics = engine::font::DefaultFontOf(world).get<FontMetrics>();
	const std::vector<std::string> lines = {"AVATAR Wave, To Yo!", "Noise: Perlin \xC3\xA9t\xC3\xA9", "LT Ty"};
	constexpr float kSize = 24.0F;
	std::vector<engine::font::PlacedGlyph> glyphs;

	engine::font::LayoutText(metrics, lines[0] + "\n" + lines[1] + "\n" + lines[2], kSize, glyphs);

	for (size_t line = 0; line < lines.size(); ++line) {
		const engine::font::PlacedGlyph* last = nullptr;
		for (const auto& glyph : glyphs) {
			if (glyph.y == static_cast<float>(line) * (kSize + 2.0F)) {
				last = &glyph;
			}
		}
		ASSERT_NE(last, nullptr);
		EXPECT_NEAR(last->x + last->advance, MeasureText(metrics, lines[line], kSize), 1e-3F) << lines[line];
	}
}

TEST(Font, EachFontMeasuresWithItsOwnMetrics) {
	const test_support::EngineWorld w;
	const flecs::world& world = w.World();
	const flecs::entity narrow =
		engine::assets::NewRuntimeAsset(world, engine::assets::AssetType::Font).set<FontMetrics>(Monospace(0.25F));
	const flecs::entity wide =
		engine::assets::NewRuntimeAsset(world, engine::assets::AssetType::Font).set<FontMetrics>(Monospace(1.0F));

	EXPECT_FLOAT_EQ(MeasureText(world, narrow, "ab", 10.0F), 5.0F + 0.2F);
	EXPECT_FLOAT_EQ(MeasureText(world, wide, "ab", 10.0F), 20.0F + 0.2F);
	EXPECT_NE(MeasureText(world, {}, "ab", 10.0F), MeasureText(world, wide, "ab", 10.0F));
}

TEST(Font, AFontFileLoadsAsOneSharedAssetMeasuringLikeTheEngineFont) {
	const test_support::EngineWorld w;
	const std::string path = WriteEngineFont().string();
	const flecs::entity font = LoadFont(w.World(), path);

	EXPECT_EQ(LoadFont(w.World(), path), font);
	EXPECT_EQ(font.get<engine::assets::AssetPath>().path, path);
	EXPECT_FLOAT_EQ(MeasureText(w.World(), font, "Hello", 20.0F), MeasureText(w.World(), {}, "Hello", 20.0F));
}

TEST(Font, AMissingFileGetsAnAssetThatMeasuresZero) {
	const test_support::EngineWorld w;
	const flecs::entity font = LoadFont(w.World(), "no/such/font.ttf");

	ASSERT_TRUE(font.is_valid());
	EXPECT_EQ(LoadFont(w.World(), "no/such/font.ttf"), font);
	EXPECT_FLOAT_EQ(MeasureText(w.World(), font, "Hello", 20.0F), 0.0F);
	EXPECT_FALSE(LoadFont(w.World(), "").is_valid());
}

TEST(Font, AnEntityUsesItsOwnFontOrTheDefault) {
	const test_support::EngineWorld w;
	const flecs::world& world = w.World();
	const flecs::entity font = LoadFont(world, WriteEngineFont().string());
	const flecs::entity plain = world.entity();
	const flecs::entity styled = world.entity().add<UseFont>(font);

	EXPECT_EQ(FontOf(plain), DefaultFontOf(world));
	EXPECT_EQ(FontOf(styled), font);
}

TEST(Font, SetDefaultFontChangesTheDefaultAndKeepsItAlive) {
	test_support::EngineWorld w;
	const flecs::world& world = w.World();
	const flecs::entity engine_font = DefaultFontOf(world);
	const flecs::entity font = LoadFont(world, WriteEngineFont().string());

	SetDefaultFont(world, font);
	w.Step();
	EXPECT_TRUE(font.is_alive());
	EXPECT_EQ(DefaultFontOf(world), font);
	EXPECT_EQ(FontOf(world.entity()), font);

	SetDefaultFont(world, {});
	w.Step();
	EXPECT_EQ(DefaultFontOf(world), engine_font);
	EXPECT_FALSE(font.is_alive()); // its last user went
}

TEST(Font, LevelJsonPointsAnEntityAtAFontByPath) {
	const std::string path = WriteEngineFont().string();
	const std::string level = R"({"entities": [{"name": "Title", "components": {"font": {"path": ")"
							  + std::filesystem::path(path).filename().string()
							  + R"("}}}]})";
	const test_support::EngineWorld in_dir(std::filesystem::path(path).parent_path().string());
	engine::level::LoadLevelFromSource(in_dir.World(), level);

	const flecs::entity title = in_dir.World().lookup("Title");
	ASSERT_TRUE(title.is_valid());
	const flecs::entity font = title.target<UseFont>();
	ASSERT_TRUE(font.is_valid());
	EXPECT_EQ(std::filesystem::path(font.get<engine::assets::AssetPath>().path), std::filesystem::path(path));
}

// --- UI layout measures with the world's fonts ---

TEST(FontLayout, ACenteredLabelIsPlacedByItsFontsWidth) {
	const test_support::EngineWorld w;
	const flecs::world& world = w.World();
	const flecs::entity narrow =
		engine::assets::NewRuntimeAsset(world, engine::assets::AssetType::Font).set<FontMetrics>(Monospace(0.5F));
	const flecs::entity wide =
		engine::assets::NewRuntimeAsset(world, engine::assets::AssetType::Font).set<FontMetrics>(Monospace(1.0F));
	SetDefaultFont(world, narrow);
	world.entity("Plain")
		.set<engine::ui::UIRect>({{.x = 0, .y = 0, .w = 200, .h = 40}})
		.set<engine::ui::Label>({.text = "ab", .font_size = 10.0F, .align = engine::ui::TextAlign::Center});
	world.entity("Wide")
		.set<engine::ui::UIRect>({{.x = 0, .y = 100, .w = 200, .h = 40}})
		.set<engine::ui::Label>({.text = "ab", .font_size = 10.0F, .align = engine::ui::TextAlign::Center})
		.add<UseFont>(wide);

	test_support::RunSystem(world, "UIBuildDrawList");

	std::vector<engine::draw2d::DrawCommand> texts;
	for (const auto& cmd : world.get<engine::draw2d::DrawList>().commands) {
		if (cmd.kind == engine::draw2d::DrawKind::Text) {
			texts.push_back(cmd);
		}
	}
	ASSERT_EQ(texts.size(), 2U);
	// "ab" at 10 is 10.2 wide in the default (half-size advances) and 20.2 in the wide font, centered in 200.
	EXPECT_FLOAT_EQ(texts[0].p0.x, 94.9F);
	EXPECT_EQ(texts[0].font, narrow.id());
	EXPECT_FLOAT_EQ(texts[1].p0.x, 89.9F);
	EXPECT_EQ(texts[1].font, wide.id());
}

// --- Scripts ---

namespace {

struct FontProbe {
	float width{-1.0F};
	std::string font;
};

} // namespace

TEST(FontScript, ScriptsMeasureTextAndSetAnEntitysFont) {
	const std::string path = WriteEngineFont().string();
	test_support::EngineWorld w;
	const flecs::world& world = w.World();
	world.component<FontProbe>().member(&FontProbe::width, "width").member(&FontProbe::font, "font");
	engine::scripting::RegisterComponentForScripts(world, world.component<FontProbe>());
	const auto prober = world.entity("Prober").set<FontProbe>({});
	const std::string source = R"(
		void Tick(Entity self, float dt) {
			FontProbe@ p = self.GetFontProbe();
			self.SetFont(")"
							   + std::filesystem::path(path).generic_string()
							   + R"(");
			p.font = self.GetFont();
			p.width = MeasureText(self, "Hello", 20.0f);
		}
	)";
	world.entity().child_of(prober).set<engine::scripting::ScriptComponent>({.inline_source = source});
	w.Step(3);

	const FontProbe& probe = prober.get<FontProbe>();
	EXPECT_EQ(std::filesystem::path(probe.font), std::filesystem::path(path));
	EXPECT_FLOAT_EQ(probe.width, MeasureText(world, {}, "Hello", 20.0F));
}
