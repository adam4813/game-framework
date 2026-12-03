#include "settings_fields.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "engine/ecs/ecs.hpp"

namespace engine::settings {

namespace {

std::byte* SingletonData(const flecs::world& world, const flecs::entity_t component) {
	return static_cast<std::byte*>(ecs_get_mut_id(world.c_ptr(), component, component));
}

bool TypeOf(const flecs::entity_t type, FieldType& out) {
	if (type == flecs::Bool) {
		out = FieldType::Bool;
	}
	else if (type == flecs::F32) {
		out = FieldType::Float;
	}
	else if (type == flecs::F64) {
		out = FieldType::Double;
	}
	else if (type == flecs::I32) {
		out = FieldType::Int;
	}
	else {
		return false;
	}
	return true;
}

// Whether `value` is the JSON type a field of `type` loads from.
bool Accepts(const FieldType type, const nlohmann::json& value) {
	switch (type) {
	case FieldType::Bool: return value.is_boolean();
	case FieldType::Int: return value.is_number_integer();
	case FieldType::Float:
	case FieldType::Double: return value.is_number();
	}
	return false;
}

} // namespace

std::vector<SettingField> ReflectFields(const flecs::world& world, const flecs::entity_t component) {
	std::vector<SettingField> fields;
	const auto* reflected = world.entity(component).try_get<flecs::Struct>();
	if (reflected == nullptr) {
		return fields;
	}
	const auto* members = ecs_vec_first_t(&reflected->members, ecs_member_t);
	for (std::int32_t i = 0; i < ecs_vec_count(&reflected->members); ++i) {
		const ecs_member_t& member = members[i];
		SettingField field{.name = member.name, .offset = member.offset};
		if (member.count > 1 || !TypeOf(member.type, field.type)) {
			continue;
		}
		if (const auto* ranges = world.entity(member.member).try_get<flecs::MemberRanges>();
			ranges != nullptr && ranges->value.max > ranges->value.min) {
			field.ranged = true;
			field.min = ranges->value.min;
			field.max = ranges->value.max;
		}
		fields.push_back(std::move(field));
	}
	return fields;
}

double GetField(const flecs::world& world, const flecs::entity_t component, const SettingField& field) {
	const std::byte* data = SingletonData(world, component) + field.offset;
	switch (field.type) {
	case FieldType::Bool: return *reinterpret_cast<const bool*>(data) ? 1.0 : 0.0;
	case FieldType::Float: return static_cast<double>(*reinterpret_cast<const float*>(data));
	case FieldType::Double: return *reinterpret_cast<const double*>(data);
	case FieldType::Int: return static_cast<double>(*reinterpret_cast<const std::int32_t*>(data));
	}
	return 0.0;
}

void SetField(const flecs::world& world, const flecs::entity_t component, const SettingField& field, double value) {
	if (field.ranged) {
		value = std::clamp(value, field.min, field.max);
	}
	std::byte* data = SingletonData(world, component) + field.offset;
	switch (field.type) {
	case FieldType::Bool: *reinterpret_cast<bool*>(data) = value != 0.0; break;
	case FieldType::Float: *reinterpret_cast<float*>(data) = static_cast<float>(value); break;
	case FieldType::Double: *reinterpret_cast<double*>(data) = value; break;
	case FieldType::Int: *reinterpret_cast<std::int32_t*>(data) = static_cast<std::int32_t>(value); break;
	}
}

nlohmann::json ReadFields(const flecs::world& world, const flecs::entity_t component) {
	nlohmann::json object = nlohmann::json::object();
	for (const SettingField& field : ReflectFields(world, component)) {
		const double value = GetField(world, component, field);
		switch (field.type) {
		case FieldType::Bool: object[field.name] = value != 0.0; break;
		case FieldType::Float: object[field.name] = static_cast<float>(value); break;
		case FieldType::Double: object[field.name] = value; break;
		case FieldType::Int: object[field.name] = static_cast<std::int32_t>(value); break;
		}
	}
	return object;
}

void WriteFields(
	const flecs::world& world,
	const flecs::entity_t component,
	const nlohmann::json& object,
	const std::string_view section
) {
	if (!object.is_object()) {
		if (!object.is_null()) {
			ecs::Log(world).warn("[Settings] Section '{}' is not a JSON object; keeping its values", section);
		}
		return;
	}
	for (const SettingField& field : ReflectFields(world, component)) {
		const auto it = object.find(field.name);
		if (it == object.end()) {
			continue;
		}
		if (!Accepts(field.type, *it)) {
			ecs::Log(world).warn("[Settings] '{}.{}' has the wrong type; keeping its value", section, field.name);
			continue;
		}
		SetField(
			world,
			component,
			field,
			field.type == FieldType::Bool ? (it->get<bool>() ? 1.0 : 0.0) : it->get<double>()
		);
	}
}

} // namespace engine::settings
