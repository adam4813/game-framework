#include "settings_modal.hpp"

#include <cctype>
#include <string>
#include <tuple>
#include <vector>

#include "engine/ui/ui.hpp"
#include "settings_api.hpp"
#include "settings_fields.hpp"
#include "settings_registry.hpp"

namespace engine::settings {

namespace {

constexpr float kModalWidth = 520.0F;
constexpr float kPadding = 28.0F;
constexpr float kTitleTop = 16.0F;
constexpr float kTitleHeight = 40.0F;
constexpr float kContentTop = 72.0F;
constexpr float kHeadingHeight = 32.0F;
constexpr float kRowHeight = 32.0F;
constexpr float kRowGap = 10.0F;
constexpr float kSectionGap = 12.0F;
constexpr float kNameWidth = 220.0F;
constexpr float kControlWidth = 220.0F;
constexpr float kColumnGap = 16.0F;
constexpr float kButtonWidth = 180.0F;
constexpr float kButtonHeight = 48.0F;
constexpr float kButtonGap = 24.0F;
constexpr float kButtonBottom = 20.0F;
constexpr float kTitleFont = 32.0F;
constexpr float kHeadingFont = 24.0F;
constexpr float kRowFont = 20.0F;

// A field the modal shows: a float (slider) or a bool (check box).
bool Shown(const SettingField& field) { return field.type == FieldType::Float || field.type == FieldType::Bool; }

struct ShownSection {
	const SettingsSection* section;
	std::vector<SettingField> fields;
};

flecs::entity LeftLabel(const flecs::world& world, const core::Rect rect, const std::string& text, const float font) {
	return ui::CreateLabel(world, rect, text, font)
		.set<ui::Label>({.text = text, .font_size = font, .color = core::colors::Text, .align = ui::TextAlign::Left});
}

void BuildRow(
	const flecs::world& world,
	const flecs::entity modal,
	const SettingsSection& section,
	const SettingField& field,
	const float x,
	const float y
) {
	std::ignore =
		LeftLabel(world, {.x = x, .y = y, .w = kNameWidth, .h = kRowHeight}, SettingLabel(field.name), kRowFont)
			.child_of(modal);

	const core::Rect control{.x = x + kNameWidth + kColumnGap, .y = y, .w = kControlWidth, .h = kRowHeight};
	const std::string name = section.key + "_" + field.name;
	const flecs::entity_t component = section.component;
	const double current = GetField(world, component, field);
	flecs::entity widget;
	if (field.type == FieldType::Float) {
		widget = ui::CreateSlider(
			world,
			control,
			static_cast<float>(current),
			field.ranged ? static_cast<float>(field.min) : 0.0F,
			field.ranged ? static_cast<float>(field.max) : 1.0F,
			[component, field](const flecs::entity slider, const float value) {
				SetField(slider.world(), component, field, value);
				CommitSettings(slider.world(), component);
			}
		);
	}
	else {
		widget = ui::CreateCheckbox(
			world,
			control,
			"",
			current != 0.0,
			[component, field](const flecs::entity checkbox, const bool on) {
				SetField(checkbox.world(), component, field, on ? 1.0 : 0.0);
				CommitSettings(checkbox.world(), component);
			}
		);
	}
	std::ignore = widget.set_name(name.c_str()).child_of(modal);
}

} // namespace

std::string SettingLabel(const std::string_view name) {
	std::string label{name};
	for (char& c : label) {
		if (c == '_') {
			c = ' ';
		}
	}
	if (!label.empty()) {
		label[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(label[0])));
	}
	return label;
}

flecs::entity BuildSettingsModal(const flecs::world& world, const flecs::entity parent, const float w, const float h) {
	std::vector<ShownSection> shown;
	float contentHeight = 0.0F;
	for (const SettingsSection& section : world.get<SettingsRegistry>().sections) {
		ShownSection entry{.section = &section, .fields = {}};
		for (SettingField& field : ReflectFields(world, section.component)) {
			if (Shown(field)) {
				entry.fields.push_back(std::move(field));
			}
		}
		if (entry.fields.empty()) {
			continue;
		}
		contentHeight +=
			kHeadingHeight + kRowGap + static_cast<float>(entry.fields.size()) * (kRowHeight + kRowGap) + kSectionGap;
		shown.push_back(std::move(entry));
	}

	const float modalHeight = kContentTop + contentHeight + kButtonGap + kButtonHeight + kButtonBottom;
	const float x = (w - kModalWidth) / 2.0F;
	const float y = (h - modalHeight) / 2.0F;
	const flecs::entity modal =
		ui::CreateModal(world, {.x = x, .y = y, .w = kModalWidth, .h = modalHeight}, {.open = false})
			.set_name("SettingsModal")
			.child_of(parent);
	std::ignore = ui::CreateLabel(
					  world,
					  {.x = x, .y = y + kTitleTop, .w = kModalWidth, .h = kTitleHeight},
					  "Settings",
					  kTitleFont
	)
					  .child_of(modal);

	const float rowX = x + kPadding;
	float rowY = y + kContentTop;
	for (const auto& [section, fields] : shown) {
		std::ignore = LeftLabel(
						  world,
						  {.x = rowX, .y = rowY, .w = kModalWidth - kPadding * 2.0F, .h = kHeadingHeight},
						  SettingLabel(section->key),
						  kHeadingFont
		)
						  .child_of(modal);
		rowY += kHeadingHeight + kRowGap;
		for (const SettingField& field : fields) {
			BuildRow(world, modal, *section, field, rowX, rowY);
			rowY += kRowHeight + kRowGap;
		}
		rowY += kSectionGap;
	}

	std::ignore = ui::CreateButton(
					  world,
					  {.x = x + (kModalWidth - kButtonWidth) / 2.0F,
					   .y = y + modalHeight - kButtonHeight - kButtonBottom,
					   .w = kButtonWidth,
					   .h = kButtonHeight},
					  "Back",
					  [modal](flecs::entity) { modal.get_mut<ui::Modal>().open = false; }
	)
					  .set_name("SettingsBackButton")
					  .child_of(modal);
	return modal;
}

} // namespace engine::settings
