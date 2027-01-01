#include "action_json.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include "key_names.hpp"

namespace engine::input {

namespace {

using nlohmann::json;

constexpr std::array kMouseButtonNames{
	std::pair{std::string_view{"left"}, MouseButton::Left},
	std::pair{std::string_view{"right"}, MouseButton::Right},
	std::pair{std::string_view{"middle"}, MouseButton::Middle},
};

constexpr std::array kMouseAxisNames{
	std::pair{std::string_view{"motion"}, MouseAxis::Motion},
	std::pair{std::string_view{"canvas_motion"}, MouseAxis::CanvasMotion},
	std::pair{std::string_view{"wheel"}, MouseAxis::Wheel},
};

// The name `value` has in `names`, which lists every value.
template<typename Names, typename Value>
std::string_view NameOf(const Names& names, const Value value) {
	return std::ranges::find(names, value, [](const auto& entry) { return entry.second; })->first;
}

// The key `j[field]` names, or Unknown when the field is absent or (a problem) names no key.
int ParseKey(const json& j, const char* field, std::vector<std::string>& problems) {
	const auto it = j.find(field);
	if (it == j.end()) {
		return KeyCode::Unknown;
	}
	const auto code = it->is_string() ? KeyCodeFromName(it->get_ref<const std::string&>()) : std::nullopt;
	if (!code) {
		problems.push_back(std::format("'{}' names unknown key {} (use a KeyCode name)", field, it->dump()));
	}
	return code.value_or(KeyCode::Unknown);
}

// What `j["mouse"]` names: a button, or an axis with its optional `scale`.
std::optional<Binding> ParseMouse(const json& j, std::vector<std::string>& problems) {
	const auto& mouse = j.at("mouse");
	const std::string name = mouse.is_string() ? mouse.get<std::string>() : std::string{};
	for (const auto& [buttonName, button] : kMouseButtonNames) {
		if (name == buttonName) {
			return MouseBinding{.button = button};
		}
	}
	for (const auto& [axisName, axis] : kMouseAxisNames) {
		if (name != axisName) {
			continue;
		}
		MouseAxisBinding binding{.axis = axis};
		if (const auto scale = j.find("scale"); scale != j.end()) {
			if (scale->is_number()) {
				binding.scale = scale->get<float>();
			}
			else {
				problems.push_back(std::format("'scale' must be a number, got {}", scale->dump()));
			}
		}
		return binding;
	}
	problems.push_back(
		std::format("unknown mouse input {} (use left, right, middle, motion, canvas_motion or wheel)", mouse.dump())
	);
	return std::nullopt;
}

std::optional<Binding> ParseBinding(const json& j, std::vector<std::string>& problems) {
	if (j.contains("key")) {
		const KeyBinding binding{.key = ParseKey(j, "key", problems)};
		return binding == KeyBinding{} ? std::nullopt : std::optional<Binding>{binding};
	}
	if (j.contains("mouse")) {
		return ParseMouse(j, problems);
	}
	if (j.contains("negative") || j.contains("positive")) {
		const Axis1DBinding binding{
			.negative = ParseKey(j, "negative", problems),
			.positive = ParseKey(j, "positive", problems),
		};
		return binding == Axis1DBinding{} ? std::nullopt : std::optional<Binding>{binding};
	}
	if (j.contains("up") || j.contains("down") || j.contains("left") || j.contains("right")) {
		const Axis2DBinding binding{
			.up = ParseKey(j, "up", problems),
			.down = ParseKey(j, "down", problems),
			.left = ParseKey(j, "left", problems),
			.right = ParseKey(j, "right", problems),
		};
		return binding == Axis2DBinding{} ? std::nullopt : std::optional<Binding>{binding};
	}
	problems.push_back(
		std::format("Binding {} has no key, mouse, negative/positive or up/down/left/right field", j.dump())
	);
	return std::nullopt;
}

// Writes the key's name under `field`; a direction with no key is left out.
void WriteKey(json& j, const char* field, const int key) {
	const auto names = KeyNames();
	const auto it = std::ranges::find(names, key, &KeyName::code);
	if (it != names.end()) {
		j[field] = it->name;
	}
}

json WriteBinding(const Binding& binding) {
	json j = json::object();
	std::visit(
		[&j]<typename T>(const T& b) {
			if constexpr (std::is_same_v<T, KeyBinding>) {
				WriteKey(j, "key", b.key);
			}
			else if constexpr (std::is_same_v<T, MouseBinding>) {
				j["mouse"] = NameOf(kMouseButtonNames, b.button);
			}
			else if constexpr (std::is_same_v<T, MouseAxisBinding>) {
				j["mouse"] = NameOf(kMouseAxisNames, b.axis);
				if (b.scale != 1.0F) {
					j["scale"] = b.scale;
				}
			}
			else if constexpr (std::is_same_v<T, Axis1DBinding>) {
				WriteKey(j, "negative", b.negative);
				WriteKey(j, "positive", b.positive);
			}
			else {
				WriteKey(j, "up", b.up);
				WriteKey(j, "down", b.down);
				WriteKey(j, "left", b.left);
				WriteKey(j, "right", b.right);
			}
		},
		binding
	);
	return j;
}

} // namespace

ActionBindings ParseBindings(const json& j, std::vector<std::string>& problems) {
	ActionBindings parsed;
	if (!j.is_array()) {
		problems.push_back(std::format("'bindings' must be an array, got {}", j.dump()));
		return parsed;
	}
	for (const auto& entry : j) {
		if (const auto binding = ParseBinding(entry, problems)) {
			parsed.bindings.push_back(*binding);
		}
	}
	return parsed;
}

void to_json(json& j, const ActionBindings& bindings) {
	j = json::array();
	for (const auto& binding : bindings.bindings) {
		j.push_back(WriteBinding(binding));
	}
}

void from_json(const json& j, ActionBindings& bindings) {
	std::vector<std::string> problems;
	bindings = ParseBindings(j, problems);
	for (const auto& problem : problems) {
		spdlog::warn("[InputModule] Bindings: {}; skipped", problem);
	}
}

void to_json(json& j, const ActionMapBindings& map) {
	json actions = json::object();
	for (const auto& [name, bindings] : map.actions) {
		actions[name]["bindings"] = bindings;
	}
	j = json{{"actions", std::move(actions)}};
}

void from_json(const json& j, ActionMapBindings& map) {
	map.actions.clear();
	const auto actions = j.find("actions");
	if (actions == j.end() || !actions->is_object()) {
		spdlog::warn("[InputModule] Saved Bindings have no 'actions' object; none read");
		return;
	}
	for (const auto& [name, action] : actions->items()) {
		if (!action.contains("bindings")) {
			spdlog::warn("[InputModule] Saved Action '{}' has no 'bindings'; skipped", name);
			continue;
		}
		std::vector<std::string> problems;
		map.actions[name] = ParseBindings(action.at("bindings"), problems);
		for (const auto& problem : problems) {
			spdlog::warn("[InputModule] Saved Action '{}': {}; skipped", name, problem);
		}
	}
}

} // namespace engine::input
