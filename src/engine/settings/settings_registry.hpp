#pragma once

#include <functional>
#include <string>
#include <vector>

#include <flecs.h>
#include <nlohmann/json.hpp>

// The registry of settings sections: what a game persists in its settings save slot.
namespace engine::settings {

// One section of the settings slot: a reflected singleton component saved under `key`. Its reflected bool, float,
// double and int members are its fields (settings_fields.hpp). `apply` puts the singleton's current value into effect
// (a gain on the mixer, fullscreen on the window).
struct SettingsSection {
	std::string key;
	flecs::entity_t component{0};
	std::function<void(const flecs::world&)> apply;
};

// Singleton: the registered sections, the save slot they persist to, and the slot's last-read JSON document. A section
// registered after LoadSettings still gets its saved values from `document`, and saving keeps the sections of the
// document that nothing registered, so a slot shared by two builds loses nothing.
struct SettingsRegistry {
	std::string slot{"settings"};
	nlohmann::json document = nlohmann::json::object();
	std::vector<SettingsSection> sections;
};

} // namespace engine::settings
