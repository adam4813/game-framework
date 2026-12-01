#include "settings_api.hpp"

#include <algorithm>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/ecs/ecs.hpp"
#include "engine/platform/platform.hpp"
#include "settings_fields.hpp"

namespace engine::settings {

namespace {

// Gives `section`'s singleton the values the last-read slot holds for it, then applies it.
void LoadSection(const flecs::world& world, const SettingsSection& section) {
	const auto& document = world.get<SettingsRegistry>().document;
	if (const auto it = document.find(section.key); it != document.end()) {
		WriteFields(world, section.component, *it, section.key);
	}
	section.apply(world);
}

} // namespace

void RegisterSettingsSection(const flecs::world& world, SettingsSection section) {
	auto& registry = world.get_mut<SettingsRegistry>();
	if (std::ranges::any_of(registry.sections, [&](const SettingsSection& s) { return s.key == section.key; })) {
		ecs::Log(world).warn("[Settings] Section '{}' is already registered; keeping the first", section.key);
		return;
	}
	registry.sections.push_back(std::move(section));
	LoadSection(world, registry.sections.back());
}

void CommitSettings(const flecs::world& world, const flecs::entity_t component) {
	const auto& sections = world.get<SettingsRegistry>().sections;
	const auto it =
		std::ranges::find_if(sections, [component](const SettingsSection& s) { return s.component == component; });
	if (it == sections.end()) {
		return;
	}
	it->apply(world);
	SaveSettings(world);
}

void LoadSettings(const flecs::world& world, const std::string_view slot) {
	auto& registry = world.get_mut<SettingsRegistry>();
	registry.slot = std::string{slot};
	registry.document = nlohmann::json::object();

	if (const std::string text = world.get<platform::PlatformRef>().ptr->ReadSave(slot); !text.empty()) {
		if (nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false); parsed.is_object()) {
			registry.document = std::move(parsed);
		}
		else {
			ecs::Log(world).warn("[Settings] Save slot '{}' is not a JSON object; using the defaults", slot);
		}
	}

	for (const SettingsSection& section : registry.sections) {
		LoadSection(world, section);
	}
}

void SaveSettings(const flecs::world& world) {
	auto& registry = world.get_mut<SettingsRegistry>();
	for (const SettingsSection& section : registry.sections) {
		registry.document[section.key] = ReadFields(world, section.component);
	}
	world.get<platform::PlatformRef>().ptr->WriteSave(registry.slot, registry.document.dump());
}

} // namespace engine::settings
