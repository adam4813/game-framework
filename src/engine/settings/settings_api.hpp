#pragma once

#include <functional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include <flecs.h>

#include "settings_registry.hpp"

namespace engine::settings {

// Adds `section` to the registry (a key already registered logs a warning and keeps the first). Its singleton takes the
// section's saved values from the last-read slot, if any, and is applied. Prefer RegisterSettings<T>.
void RegisterSettingsSection(const flecs::world& world, SettingsSection section);

// Applies the section of `component` and saves the slot. RegisterSettings<T> calls it whenever the singleton is set or
// modified; call it yourself only after writing a section's singleton through a raw pointer.
void CommitSettings(const flecs::world& world, flecs::entity_t component);

// Registers the reflected singleton T as the settings section `key`: it is saved under that key in the slot, loaded
// from it, and listed in the settings modal. `apply` puts a value into effect. T must be default-constructible and
// reflected with `.member<>()` (bool, float, double and int fields; `.range(min, max)` bounds a number). The singleton
// is set to its defaults if it is absent, then takes its saved values and is applied. From then on,
// `world.set<T>(v)` (or `get_mut<T>()` followed by `modified<T>()`) applies and saves the change. Call once per
// section, in a module constructor or at startup; it and LoadSettings may come in either order.
template<typename T>
void RegisterSettings(
	const flecs::world& world,
	std::string key,
	std::function<void(const flecs::world&, const T&)> apply
) {
	if (!world.has<T>()) {
		world.set<T>({});
	}
	const flecs::entity_t component = world.component<T>().id();
	const std::string observerName = "CommitSettings_" + key;
	RegisterSettingsSection(
		world,
		{.key = std::move(key), .component = component, .apply = [apply = std::move(apply)](const flecs::world& w) {
			 apply(w, w.get<T>());
		 }}
	);
	std::ignore = world.observer<const T>(observerName.c_str())
					  .event(flecs::OnSet)
					  .each([component](const flecs::entity e, const T&) {
						  if (e.id() == component) {
							  CommitSettings(e.world(), component);
						  }
					  });
}

// Reads save slot `slot` (remembered for later saves) and gives every registered section its saved values, then
// applies each. The slot is a JSON object of sections (`{"audio": {...}, "display": {...}}`). A missing slot, section
// or field keeps the current (default) values silently; a slot that isn't a JSON object, or a field of the wrong type,
// keeps them with a warning. Numbers are clamped to their field's range. Never throws. Call once at startup, after the
// world has its save backend (RunApp sets it before the game module).
void LoadSettings(const flecs::world& world, std::string_view slot);

// Writes every registered section into the slot, keeping the slot's sections that nothing registered. Whether it was
// saved (save::Write).
bool SaveSettings(const flecs::world& world);

} // namespace engine::settings
