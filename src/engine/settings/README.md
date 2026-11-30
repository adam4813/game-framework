# Settings Module

Player settings every game wants, persisted through a save slot: music and sound-effect volume, a mute for each, and
fullscreen. Optional: `GetModuleRegistry().Import(world, {"settings"})`, then call `settings::LoadSettings` once at
startup.

## Structure

- **settings_components.hpp** — `AudioSettings`, `DisplaySettings`, `SettingsConfig` (the save slot name) singletons and
  the `MusicLevel` component. All reflected.
- **settings_api.hpp/cpp** — `LoadSettings`, `SetAudioSettings`, `SetDisplaySettings`, `MusicGain`, `SfxGain`.
- **settings_module.hpp/cpp** — `SettingsModule`: registers the singletons at their defaults and `ApplyMusicSettings`.
- **settings_modal.hpp/cpp** — `BuildSettingsModal`.

## Usage

```cpp
registry.Import(world, {"settings"});
engine::settings::LoadSettings(world, "mygame_settings"); // the save slot; "settings" until called
```

- `LoadSettings` reads the slot (JSON `{"audio": {...}, "display": {...}}`) and applies it. A missing slot gives the
  defaults. A slot that isn't a JSON object gives the defaults and one warning; a field of the wrong type keeps its
  default. It never throws.
- `SetAudioSettings` / `SetDisplaySettings` set the singleton, apply it, and write the slot. Never `set<>` the
  singletons directly: nothing would apply or save the change.
- **Music**: put `MusicLevel` beside an `audio::Music`. `ApplyMusicSettings` (`PreUpdate`, not `Pausable`, in every
  scene) writes `Music::volume = MusicLevel::volume * gain` each frame, so music follows the setting paused or not,
  and a game fades a track by changing `MusicLevel::volume`.
- **Sound effects**: the sound-effect gain goes to the asset cache (`assets::SetSoundGain`), which sets the volume of
  every loaded sound and of each one loaded later. It doesn't matter who loaded the sound (a `SoundEffect`, a button's
  click, a game's own `LoadSound`), and it composes with `audio::PlaySound`, which only sets pitch and plays.
- **Fullscreen** goes through `Platform::SetFullscreen`.

## Settings modal

`BuildSettingsModal(world, parent, w, h)` builds a closed `Modal` (name `SettingsModal`) with Music and Sound effects
rows (`MusicSlider`, `MusicMute`, `SfxSlider`, `SfxMute`), a `FullscreenCheckbox` and a `SettingsBackButton`, from the
`ui` factories and the UI theme. Open it with `modal.get_mut<ui::Modal>().open = true` from a title-screen or
pause-menu button. See the sandbox title scene (`games/sandbox/src/game/title_scene.cpp`) and pause menu
(`cube_scene.cpp`).
