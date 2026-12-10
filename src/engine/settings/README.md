# Settings Module

Player settings that survive a restart, as **sections** of one save slot. A section is a reflected singleton
component registered under a key; the module saves, loads, clamps and shows it from its Flecs reflection, so a new
section is a struct, its `.member<>()` calls and one `RegisterSettings` line. The module registers the `audio`
section itself; a game adds its own (fullscreen, controls, accessibility).

Optional: `GetModuleRegistry().Import(world, {"settings"})`, register the game's sections, then call `LoadSettings`
once at startup. It imports the save module and keeps the slot through `save::Read` / `save::Write`, so the settings
land wherever the world's save backend puts slots (nowhere in a headless world with no backend set).

## Structure

- **settings_registry.hpp** — `SettingsSection` and the `SettingsRegistry` singleton (slot, sections, the slot's
  last-read JSON document).
- **settings_api.hpp/cpp** — `RegisterSettings<T>`, `LoadSettings`, `SaveSettings`, `CommitSettings`.
- **settings_fields.hpp/cpp** — a section's fields read from its reflection: `ReflectFields`, `ReadFields`,
  `WriteFields`, `GetField`, `SetField`.
- **audio_settings.hpp/cpp** — the built-in `AudioSettings` section, applied to `audio::AudioMix`.
- **settings_module.hpp/cpp** — `SettingsModule`: registers the registry and the audio section.
- **settings_modal.hpp/cpp** — `BuildSettingsModal`, `SettingLabel`.

## Usage

```cpp
struct DisplaySettings {
	bool fullscreen{false};
};

registry.Import(world, {"settings"});
world.component<DisplaySettings>().member<bool>("fullscreen");
engine::settings::RegisterSettings<DisplaySettings>(world, "display", [](const flecs::world& w, const DisplaySettings& d) {
	w.get<engine::platform::PlatformRef>().ptr->SetFullscreen(d.fullscreen);
});
engine::settings::LoadSettings(world, "mygame_settings"); // the slot: {"audio": {...}, "display": {...}}
```

- **Fields** are a section's reflected `bool`, `float`, `double` and `int32` members. Give a number `.range(min, max)`
  and loading clamps to it and the modal's slider spans it. Members of other types are neither saved nor shown.
- **Changing a setting**: `world.set<T>(v)`, or `get_mut<T>()` then `modified<T>()`. The section's `OnSet` observer
  applies and saves it.
- **Loading** (`LoadSettings`): a missing slot, section or field keeps the defaults silently. A slot that isn't a JSON
  object, or a field of the wrong JSON type, keeps them with a warning. It never throws. A section registered after
  `LoadSettings` still takes its saved values, so the two can come in either order.
- **Saving** writes every registered section and keeps the slot's sections nothing registered.

## The audio section

`AudioSettings` (`music_volume`, `effects_volume` in 0..1, `music_muted`, `effects_muted`) sets `audio::AudioMix`: a
channel's gain is its volume, or 0 while muted. The audio module applies the mix, so the settings reach every track
and every sound played through `audio::PlaySound` (a `SoundEffect`, a UI widget's click, a script), paused or not.

## Settings modal

`BuildSettingsModal(world, parent, w, h)` builds a closed `Modal` (name `SettingsModal`) listing every section under a
heading made from its key: a slider per `float` field and a check box per `bool` field, each named
`<section>_<field>` (`audio_music_volume`), and a `SettingsBackButton`. Each widget writes its field and commits it.
Open it with `modal.get_mut<ui::Modal>().open = true` from a title-screen or pause-menu button; see the sandbox title
scene (`games/sandbox/src/game/title_scene.cpp`), pause menu (`cube_scene.cpp`) and display section
(`display_settings.cpp`).
