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
#include "engine/ecs/ecs.hpp"
#include "engine/level/level.hpp"
#include "engine/scripting/scripting.hpp"

namespace engine::font {

namespace {

// The bytes of the file at `path`; empty when it can't be read.
std::vector<uint8_t> ReadFile(const std::string_view path) {
	std::ifstream file{std::string{path}, std::ios::binary};
	if (!file) {
		return {};
	}
	return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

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
	world.component<FontMetrics>();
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
		assets::Use<UseFont>(e, LoadFont(e.world(), assets::ResolveAsset(e.world(), j.value("path", std::string{}))));
	});

	// === Script globals: string GetFont(Entity) and SetFont(Entity, const string &in path) ===
	scripting::RegisterAssetRoleForScripts<UseFont>(world, "Font", [](const flecs::entity e, const std::string& path) {
		assets::Use<UseFont>(e, LoadFont(e.world(), path));
	});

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
		[](scripting::ScriptCallContext& ctx, const flecs::world& w) {
			const auto* ref = static_cast<scripting::ScriptEntityRef*>(ctx.GetArgObject(0));
			const flecs::entity e = ref != nullptr ? ref->GetEntity() : flecs::entity{};
			const flecs::entity font = e.is_valid() ? FontOf(e) : flecs::entity{};
			ctx.SetReturnFloat(MeasureText(w, font, ctx.GetArgString(1), ctx.GetArgFloat(2)));
		}
	);
}

flecs::entity LoadFont(const flecs::world& world, const std::string_view path) {
	return assets::LoadPathAsset(world, assets::AssetType::Font, path, [&](const flecs::entity font) {
		std::optional<FontMetrics> metrics = ReadFontMetrics(ReadFile(path));
		if (!metrics) {
			ecs::Log(world).warn("[FontModule] Failed to load font '{}'", path);
		}
		font.set<FontMetrics>(std::move(metrics).value_or(FontMetrics{}));
	});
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

float MeasureText(const FontMetrics& metrics, const std::string_view text, const float size) {
	if (metrics.advances.empty()) {
		return 0.0F;
	}
	const float question = metrics.advances['?'];
	float widest = 0.0F;
	float line = 0.0F;
	int glyphs = 0;
	const auto end_line = [&] {
		if (glyphs > 0) {
			widest = std::max(widest, line * size + static_cast<float>(glyphs - 1) * size * kGlyphSpacing);
		}
		line = 0.0F;
		glyphs = 0;
	};
	for (size_t i = 0; i < text.size();) {
		const char32_t c = NextCodepoint(text, i);
		if (c == U'\n') {
			end_line();
			continue;
		}
		line += IsMeasured(c) ? metrics.advances[c] : question;
		++glyphs;
	}
	end_line();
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
