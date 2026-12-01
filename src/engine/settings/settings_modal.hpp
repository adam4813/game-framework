#pragma once

#include <string>
#include <string_view>

#include <flecs.h>

namespace engine::settings {

// Builds the settings modal under `parent` and returns it, closed. It lists every registered section, in registration
// order, under a heading made from its key; under each, one row per field: a slider for a float (spanning its range,
// else 0..1) and a check box for a bool. Other field types are saved but not shown. A row is named
// `<section>_<field>` (e.g. `audio_music_volume`) for the Remote API, and a Back button (`SettingsBackButton`) closes
// the modal. `w` x `h` is the screen the modal centers in. Open it with `modal.get_mut<ui::Modal>().open = true`.
// Each widget writes its field and commits it (applies and saves), so the modal needs no game code and works from a
// title screen or a pause menu alike. It shows the values current when it is built, so build it in a scene's Load(),
// after the sections are registered.
flecs::entity BuildSettingsModal(const flecs::world& world, flecs::entity parent, float w, float h);

// `snake_case` as a heading or row label: "music_volume" -> "Music volume".
[[nodiscard]] std::string SettingLabel(std::string_view name);

} // namespace engine::settings
