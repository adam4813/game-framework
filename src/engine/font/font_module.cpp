#include "font_module.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::font {

namespace {

// What a malformed UTF-8 byte reads as: U+FFFD, the replacement character.
constexpr char32_t kReplacement = 0xFFFD;

// The next codepoint of UTF-8 `text` at `i`, moving `i` past it. A malformed byte reads as one kReplacement.
char32_t NextCodepoint(const std::string_view text, size_t& i) {
	const auto byte = [&](const size_t at) { return static_cast<uint8_t>(text[at]); };
	const uint8_t lead = byte(i);
	size_t length = 1;
	char32_t c = lead;
	if (lead >= 0xF0 && lead < 0xF8) {
		length = 4;
		c = lead & 0x07U;
	}
	else if (lead >= 0xE0) {
		length = lead < 0xF0 ? 3 : 1;
		c = lead & 0x0FU;
	}
	else if (lead >= 0xC0) {
		length = 2;
		c = lead & 0x1FU;
	}
	else if (lead >= 0x80) {
		++i;
		return kReplacement;
	}
	if (length == 1) {
		++i;
		return lead < 0x80 ? c : kReplacement;
	}
	if (i + length > text.size()) {
		++i;
		return kReplacement;
	}
	for (size_t k = 1; k < length; ++k) {
		if ((byte(i + k) & 0xC0U) != 0x80U) {
			++i;
			return kReplacement;
		}
		c = (c << 6U) | (byte(i + k) & 0x3FU);
	}
	i += length;
	return c;
}

// The entity whose (UseFont, font) pair is the world's default font.
flecs::entity DefaultFontHolder(const flecs::world& world) { return world.component<DefaultFont>(); }

} // namespace

FontModule::FontModule(const flecs::world& world) {
	// The advances stay out of reflection, like an image's pixels.
	world.component<FontMetrics>().add(flecs::Sparse); // the RenderFrame points at it, see AssetsModule
	world.component<DefaultFont>();
	world.component<EngineFont>().member<flecs::entity_t>("font");
	assets::RegisterAssetRole<UseFont>(world);

	// The engine's own font: a runtime Asset, alive for the world's life.
	FontMetrics metrics = ReadFontMetrics(EngineFontFile()).value_or(FontMetrics{});
	const flecs::entity engine_font =
		assets::NewRuntimeAsset(world, assets::AssetType::Font).set<FontMetrics>(std::move(metrics));
	world.set<EngineFont>({.font = engine_font.id()});
	DefaultFontHolder(world).add<UseFont>(engine_font);

	level::RegisterComponentLoader(world, "font", [](const flecs::entity e, const nlohmann::json& j) {
		assets::UsePath<UseFont>(e, j.value("path", std::string{}));
	});

	assets::RegisterAssetRoleForScripts<UseFont>(world, "Font");

	// === Script global: float MeasureText(Entity, const string &in text, float size) ===
	// The width of `text` at `size` pixels in the entity's font (FontOf).
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = "MeasureText",
			.return_type = scripting::ScriptValueType::MakeFloat(),
			.params =
				{{.type = scripting::ScriptValueType::MakeObject(world.component<scripting::ScriptEntityRef>()),
				  .by_reference = false,
				  .name = "entity"},
				 {.type = scripting::ScriptValueType::MakeString(), .by_reference = true, .name = "text"},
				 {.type = scripting::ScriptValueType::MakeFloat(), .by_reference = false, .name = "size"}},
		},
		[](scripting::IScriptCallContext& ctx, const flecs::world& w) {
			const flecs::entity e = scripting::ScriptEntityArg(ctx, 0);
			const flecs::entity font = e.is_valid() ? FontOf(e) : flecs::entity{};
			ctx.SetReturnFloat(MeasureText(w, font, ctx.GetArgString(1), ctx.GetArgFloat(2)));
		}
	);
}

std::vector<uint8_t> ReadFontFile(const std::string_view path) {
	std::ifstream file{std::string{path}, std::ios::binary};
	if (!file) {
		return {};
	}
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

flecs::entity LoadFont(const flecs::world& world, const std::string_view path) {
	return assets::LoadPathAsset(
		world,
		assets::AssetType::Font,
		path,
		[&](const flecs::entity font, const std::string& file) {
			std::optional<FontMetrics> metrics = ReadFontMetrics(ReadFontFile(file));
			if (!metrics) {
				ecs::Log(world).warn("[FontModule] Failed to load font '{}'", file);
			}
			font.set<FontMetrics>(std::move(metrics).value_or(FontMetrics{}));
		}
	);
}

flecs::entity DefaultFontOf(const flecs::world& world) {
	if (!ecs::IsRegistered<DefaultFont>(world)) {
		return {};
	}
	return DefaultFontHolder(world).target<UseFont>();
}

void SetDefaultFont(const flecs::world& world, const flecs::entity font) {
	if (!ecs::HasSingleton<EngineFont>(world)) {
		return;
	}
	DefaultFontHolder(world).add<UseFont>(font ? font : world.entity(world.get<EngineFont>().font));
}

flecs::entity FontOf(const flecs::entity entity) {
	if (!ecs::IsRegistered<UseFont>(entity.world())) {
		return {};
	}
	if (const flecs::entity own = entity.target<UseFont>()) {
		return own;
	}
	return DefaultFontOf(entity.world());
}

void LayoutText(
	const FontMetrics& metrics,
	const std::string_view text,
	const float size,
	std::vector<PlacedGlyph>& out
) {
	out.clear();
	if (metrics.advances.empty()) {
		return;
	}
	float y = 0.0F;
	size_t line_start = 0; // the line's first glyph in `out`
	for (size_t i = 0; i < text.size();) {
		const char32_t read = NextCodepoint(text, i);
		if (read == U'\n') {
			y += size + kLineSpacing;
			line_start = out.size();
			continue;
		}
		const char32_t c = IsMeasured(read) ? read : U'?';
		float x = 0.0F;
		if (out.size() > line_start) {
			const PlacedGlyph& previous = out.back();
			x = previous.x + previous.advance + (metrics.Kerning(previous.codepoint, c) + kGlyphSpacing) * size;
		}
		out.push_back({.codepoint = c, .x = x, .y = y, .advance = metrics.advances[c] * size});
	}
}

float MeasureText(const FontMetrics& metrics, const std::string_view text, const float size) {
	thread_local std::vector<PlacedGlyph> glyphs;
	LayoutText(metrics, text, size, glyphs);
	float widest = 0.0F;
	for (const PlacedGlyph& glyph : glyphs) {
		widest = std::max(widest, glyph.x + glyph.advance);
	}
	return widest;
}

float MeasureText(const flecs::world& world, flecs::entity font, const std::string_view text, const float size) {
	if (!font) {
		font = DefaultFontOf(world);
	}
	const auto* metrics = font ? font.try_get<FontMetrics>() : nullptr;
	return metrics != nullptr ? MeasureText(*metrics, text, size) : 0.0F;
}

} // namespace engine::font
