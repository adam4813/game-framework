#include "surface_inputs.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/assets/assets.hpp"
#include "engine/core/core.hpp"
#include "engine/ecs/ecs.hpp"
#include "render_components.hpp"

namespace engine::render {

namespace {

// The name a log line gives the material: its entity name, or its id when it has none.
std::string NameOf(const flecs::entity material) {
	const char* name = material.name().c_str();
	return name != nullptr && *name != '\0' ? std::string{name} : std::to_string(material.id());
}

// The interface of `material`'s surface shader, or null.
const assets::SurfaceInterface* FindInterface(const flecs::entity material) {
	const flecs::entity shader = material.target<assets::UseShader>();
	return shader.is_valid() ? shader.try_get<assets::SurfaceInterface>() : nullptr;
}

// FindInterface, logging why `key` is ignored when there is none.
const assets::SurfaceInterface* RequireInterface(const flecs::entity material, const std::string_view key) {
	const auto* surface = FindInterface(material);
	if (surface == nullptr) {
		ecs::Log(material.world())
			.warn(
				"[Render] assets::Material '{}' has no surface shader with a shaders.json entry; '{}' ignored",
				NameOf(material),
				key
			);
	}
	return surface;
}

void LogUnknown(
	const flecs::entity material,
	const assets::SurfaceInterface& surface,
	const char* what,
	const std::string_view key
) {
	ecs::Log(material.world())
		.warn(
			"[Render] assets::Material '{}', shader '{}': unknown {} '{}', ignored",
			NameOf(material),
			surface.entry.path,
			what,
			key
		);
}

// The material's SurfaceInputs to change: a copy, set back whole, so a stage queues it as one write.
assets::SurfaceInputs InputsOf(const flecs::entity material) {
	const auto* inputs = material.try_get<assets::SurfaceInputs>();
	return inputs != nullptr ? *inputs : assets::SurfaceInputs{};
}

} // namespace

bool SetSurfaceFlag(const flecs::entity material, const std::string_view flag, const bool on) {
	const auto* surface = RequireInterface(material, flag);
	if (surface == nullptr) return false;
	if (std::ranges::find(surface->entry.flags, flag) == surface->entry.flags.end()) {
		LogUnknown(material, *surface, "flag", flag);
		return false;
	}
	assets::SurfaceInputs inputs = InputsOf(material);
	const auto found = std::ranges::find(inputs.flags, flag);
	if (on && found == inputs.flags.end()) {
		inputs.flags.emplace_back(flag);
	}
	else if (!on && found != inputs.flags.end()) {
		inputs.flags.erase(found);
	}
	material.set<assets::SurfaceInputs>(std::move(inputs));
	return true;
}

bool SetSurfaceParam(const flecs::entity material, const std::string_view name, const glm::vec4& value) {
	const auto* surface = RequireInterface(material, name);
	if (surface == nullptr) return false;
	if (surface->entry.FindParam(name) == nullptr) {
		LogUnknown(material, *surface, "param", name);
		return false;
	}
	assets::SurfaceInputs inputs = InputsOf(material);
	const auto found = std::ranges::find(inputs.params, name, &assets::SurfaceParam::name);
	if (found != inputs.params.end()) {
		found->value = value;
	}
	else {
		inputs.params.push_back({.name = std::string{name}, .value = value});
	}
	material.set<assets::SurfaceInputs>(std::move(inputs));
	return true;
}

bool SetSurfaceTexture(const flecs::entity material, const std::string_view name, const flecs::entity texture) {
	const auto* surface = RequireInterface(material, name);
	if (surface == nullptr) return false;
	const auto& textures = surface->entry.textures;
	const auto found = std::ranges::find(textures, name);
	if (found == textures.end()) {
		LogUnknown(material, *surface, "texture", name);
		return false;
	}
	const flecs::entity role =
		material.world().entity(surface->roles[static_cast<std::size_t>(found - textures.begin())]);
	if (texture.is_valid()) {
		material.add(role, texture);
	}
	else {
		material.remove(role, flecs::Wildcard);
	}
	return true;
}

void LoadShaderComponent(const flecs::entity material, const nlohmann::json& j) {
	const flecs::world world = material.world();
	if (j.contains("stages")) {
		// The "stages" list of before #220: name the entity, since it now loads no shader.
		ecs::Log(world).warn(
			"[Render] '{}': \"shader\": {{\"stages\"}} is gone; use \"material\" fields or \"shader\": "
			"{{\"path\"}} (docs/render-migration.md)",
			NameOf(material)
		);
	}
	const std::string path = j.value("path", std::string{});
	// A new Asset reads its interface as it's made; one loaded before reads it again, the manifest may have changed.
	const bool loaded_before = assets::FindPathAsset(world, assets::AssetType::Shader, path).is_valid();
	assets::UsePath<assets::UseShader>(material, path);
	const flecs::entity shader = material.target<assets::UseShader>();
	if (!shader.is_valid()) return;
	if (loaded_before) {
		assets::ReadSurfaceInterface(shader);
	}
	const auto* surface = FindInterface(material);
	if (surface == nullptr) {
		// The shader's own line names its file; each key the material sets names the material too.
		for (const char* group : {"flags", "textures", "params"}) {
			const auto keys = j.find(group);
			if (keys == j.end()) continue;
			if (keys->is_array()) {
				for (const auto& key : *keys) {
					RequireInterface(material, key.is_string() ? key.get<std::string>() : key.dump());
				}
			}
			else if (keys->is_object()) {
				for (const auto& item : keys->items()) {
					RequireInterface(material, item.key());
				}
			}
		}
		return;
	}

	if (const auto flags = j.find("flags"); flags != j.end() && flags->is_array()) {
		for (const auto& flag : *flags) {
			SetSurfaceFlag(material, flag.is_string() ? flag.get<std::string>() : flag.dump(), true);
		}
	}
	if (const auto textures = j.find("textures"); textures != j.end() && textures->is_object()) {
		for (const auto& [name, file] : textures->items()) {
			const std::string file_path = file.is_string() ? file.get<std::string>() : std::string{};
			const bool known = std::ranges::find(surface->entry.textures, name) != surface->entry.textures.end();
			// An unknown name is logged without loading its file.
			const flecs::entity texture = known ? assets::LoadTexture(world, file_path) : flecs::entity{};
			SetSurfaceTexture(material, name, texture);
		}
	}
	if (const auto params = j.find("params"); params != j.end() && params->is_object()) {
		for (const auto& [name, value] : params->items()) {
			const gfx::ManifestParam* param = surface->entry.FindParam(name);
			const auto read = param != nullptr ? gfx::ReadParamValue(*param, value) : std::nullopt;
			if (param != nullptr && !read) {
				ecs::Log(world).warn(
					"[Render] assets::Material '{}', shader '{}': param '{}' can't take {}, ignored",
					NameOf(material),
					surface->entry.path,
					name,
					value.dump()
				);
				continue;
			}
			SetSurfaceParam(material, name, read.value_or(glm::vec4{0.0F})); // logs an unknown name
		}
	}
}

} // namespace engine::render
