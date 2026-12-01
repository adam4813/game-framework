#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include <flecs.h>
#include <nlohmann/json.hpp>

// A settings section's fields, read from the component's Flecs reflection. Saving, loading and the settings modal all
// walk these, so a section needs no code beyond `.member<>()` (and `.range()` for a bounded number).
namespace engine::settings {

enum class FieldType { Bool, Float, Double, Int };

// One reflected member of a section's component.
struct SettingField {
	std::string name;
	FieldType type{FieldType::Bool};
	std::int32_t offset{0};
	// The member's `.range(min, max)`, when it has one: loading clamps to it and the modal's slider spans it.
	bool ranged{false};
	double min{0.0};
	double max{0.0};
};

// The bool, float, double and int members of `component`, in declaration order. Members of any other type are left
// out (and so are neither saved nor shown).
[[nodiscard]] std::vector<SettingField> ReflectFields(const flecs::world& world, flecs::entity_t component);

// The singleton `component`'s fields as a JSON object.
[[nodiscard]] nlohmann::json ReadFields(const flecs::world& world, flecs::entity_t component);

// Writes the members of `object` into the singleton `component`. A missing member keeps its value, a member of the
// wrong JSON type keeps its value and logs a warning naming `section`, a number is clamped to its field's range, and
// a member that isn't a field is ignored. A non-object `object` writes nothing (a warning unless it is null). Never
// throws. Doesn't mark the component modified.
void WriteFields(
	const flecs::world& world,
	flecs::entity_t component,
	const nlohmann::json& object,
	std::string_view section
);

// Reads and writes one field of the singleton `component`, as a double for the numeric types and 0/1 for a bool.
// Writing clamps to the field's range. Neither marks the component modified.
[[nodiscard]] double GetField(const flecs::world& world, flecs::entity_t component, const SettingField& field);
void SetField(const flecs::world& world, flecs::entity_t component, const SettingField& field, double value);

} // namespace engine::settings
