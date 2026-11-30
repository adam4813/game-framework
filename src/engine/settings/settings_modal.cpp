#include "settings_modal.hpp"

#include <string>
#include <tuple>

#include "engine/ui/ui.hpp"
#include "settings_api.hpp"
#include "settings_components.hpp"

namespace engine::settings {

namespace {

constexpr float kModalWidth = 520.0F;
constexpr float kModalHeight = 330.0F;
constexpr float kPadding = 28.0F;
constexpr float kTitleTop = 16.0F;
constexpr float kRowTop = 76.0F;
constexpr float kRowHeight = 36.0F;
constexpr float kRowGap = 16.0F;
constexpr float kNameWidth = 150.0F;
constexpr float kSliderWidth = 190.0F;
constexpr float kMuteWidth = 100.0F;
constexpr float kColumnGap = 16.0F;
constexpr float kButtonWidth = 180.0F;
constexpr float kButtonHeight = 48.0F;
constexpr float kButtonBottom = 20.0F;
constexpr float kTitleFont = 32.0F;
constexpr float kRowFont = 22.0F;

// Which channel of AudioSettings a row edits.
struct VolumeRow {
	const char* name;
	const char* id; // names the row's widgets for the Remote API, e.g. "MusicSlider"
	float AudioSettings::* volume;
	bool AudioSettings::* muted;
};

void BuildRow(const flecs::world& world, const flecs::entity modal, const VolumeRow& row, const float x, const float y) {
	const AudioSettings& current = world.get<AudioSettings>();
	std::ignore = ui::CreateLabel(world, {.x = x, .y = y, .w = kNameWidth, .h = kRowHeight}, row.name, kRowFont)
					  .set<ui::Label>(
						  {.text = row.name,
						   .font_size = kRowFont,
						   .color = core::colors::Text,
						   .align = ui::TextAlign::Left}
					  )
					  .child_of(modal);

	const float sliderX = x + kNameWidth + kColumnGap;
	std::ignore =
		ui::CreateSlider(
			world,
			{.x = sliderX, .y = y, .w = kSliderWidth, .h = kRowHeight},
			current.*row.volume,
			0.0F,
			1.0F,
			[w = world, volume = row.volume](const float value) {
				AudioSettings settings = w.get<AudioSettings>();
				settings.*volume = value;
				SetAudioSettings(w, settings);
			}
		)
			.set_name((std::string{row.id} + "Slider").c_str())
			.child_of(modal);

	std::ignore = ui::CreateCheckbox(
					  world,
					  {.x = sliderX + kSliderWidth + kColumnGap, .y = y, .w = kMuteWidth, .h = kRowHeight},
					  "Mute",
					  current.*row.muted,
					  [w = world, muted = row.muted](const bool checked) {
						  AudioSettings settings = w.get<AudioSettings>();
						  settings.*muted = checked;
						  SetAudioSettings(w, settings);
					  }
	)
					  .set_name((std::string{row.id} + "Mute").c_str())
					  .child_of(modal);
}

} // namespace

flecs::entity BuildSettingsModal(const flecs::world& world, const flecs::entity parent, const float w, const float h) {
	const float x = (w - kModalWidth) / 2.0F;
	const float y = (h - kModalHeight) / 2.0F;
	const flecs::entity modal =
		ui::CreateModal(world, {.x = x, .y = y, .w = kModalWidth, .h = kModalHeight}, {.open = false})
			.set_name("SettingsModal")
			.child_of(parent);
	std::ignore =
		ui::CreateLabel(world, {.x = x, .y = y + kTitleTop, .w = kModalWidth, .h = 40.0F}, "Settings", kTitleFont)
			.child_of(modal);

	const float rowX = x + kPadding;
	BuildRow(
		world,
		modal,
		{.name = "Music", .id = "Music", .volume = &AudioSettings::music_volume, .muted = &AudioSettings::music_muted},
		rowX,
		y + kRowTop
	);
	BuildRow(
		world,
		modal,
		{.name = "Sound effects",
		 .id = "Sfx",
		 .volume = &AudioSettings::sfx_volume,
		 .muted = &AudioSettings::sfx_muted},
		rowX,
		y + kRowTop + kRowHeight + kRowGap
	);

	std::ignore = ui::CreateCheckbox(
					  world,
					  {.x = rowX, .y = y + kRowTop + (kRowHeight + kRowGap) * 2.0F, .w = kNameWidth * 2.0F, .h = kRowHeight},
					  "Fullscreen",
					  world.get<DisplaySettings>().fullscreen,
					  [w = world](const bool checked) { SetDisplaySettings(w, {.fullscreen = checked}); }
	)
					  .set_name("FullscreenCheckbox")
					  .child_of(modal);

	std::ignore = ui::CreateButton(
					  world,
					  {.x = x + (kModalWidth - kButtonWidth) / 2.0F,
					   .y = y + kModalHeight - kButtonHeight - kButtonBottom,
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
