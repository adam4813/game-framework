#pragma once

#include <flecs.h>

namespace engine::settings {

// Builds the settings modal under `parent` and returns it, closed: a Music and a Sound effects row (slider plus Mute
// check box), a Fullscreen check box and a Back button. `w` x `h` is the screen the modal centers in. Open it with
// `modal.get_mut<ui::Modal>().open = true`; Back closes it. The widgets call SetAudioSettings / SetDisplaySettings,
// so the modal needs no game code and works from a title screen or a pause menu alike. The settings module must be
// imported before this is called (a scene's Load() is the usual place).
flecs::entity BuildSettingsModal(const flecs::world& world, flecs::entity parent, float w, float h);

} // namespace engine::settings
