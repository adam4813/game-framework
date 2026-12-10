# Audio Module

Two kinds of audio, both played through the world's `IAudioBackend`:

- **File-based**: `SoundEffect` / `Music` components, each naming a sound / music Asset (ADR 0012) through a
  `(UseSound, sound)` / `(UseMusic, music)` pair, and played by the `SoundEffectPlayback` and `MusicPlayback` systems.
  The module loads an Asset's file when a pair first names it (`LoadUsedSound` / `LoadUsedMusic`), keeps the
  backend's handle on the Asset (`SoundHandle` / `MusicHandle`), and unloads it with the Asset (`UnloadSound` /
  `UnloadMusic`). `SoundHandleOf(e)` / `MusicHandleOf(e)` read an entity's handle; scripts get `e.GetSound()` /
  `e.SetSound(path)` and `e.GetMusicTrack()` / `e.SetMusicTrack(path)`.
- **Procedural**: one synthesized stream that the backend pulls from a `SynthSource` on the
  audio thread.

## Backend

`AudioBackendSingleton` owns the world's `IAudioBackend` (`audio_backend.hpp`), which games never call. The base class is
the null adapter, installed by the module when nothing was set, so a headless world is silent with no setup. `RunApp`
replaces it with `MiniaudioAudio` (`miniaudio/`), for desktop and the web. A test records what reached the backend with
its own subclass: `audio::SetBackend(world, std::make_unique<RecordingAudio>())` before it loads a sound
(`tests/unit/audio_backend_test.cpp`).

`MiniaudioAudio` plays WAV and Ogg Vorbis (`stb_vorbis`) files; no other format is built in. Sounds are decoded whole when
loaded, and music is streamed. The mix is stereo at 48 kHz, with every sound centered at the level raylib's mixer gave
it (`kMasterGain`), which the games' volumes were set by. `MiniaudioAudio{MiniaudioAudio::Output::Offline}` opens no
device: `Read()` returns the mix, so a test checks what a player would hear (`tests/unit/miniaudio_audio_test.cpp`).
Include miniaudio through `miniaudio/miniaudio_config.hpp` only.

## Play options

`audio::PlaySound(world, handle, {.pitch, .volume, .min_gap, .pitch_spread})` plays a loaded handle under options, and
returns false when nothing played (a negative handle, or a play inside the gap).

- `pitch`: pitch and speed multiplier, 1 as recorded.
- `volume`: 0..1, on top of the mix's `effects_gain`.
- `min_gap`: seconds of world time between plays of the same handle. A sound fired many times in a frame plays once.
- `pitch_spread`: each play's pitch is drawn from `pitch * (1 +/- the spread)`. The draw comes from a stream of its own
  (`AudioPlayState::pitch_rng`), never `ecs::RngState`, so adding a sound never shifts a gameplay roll.
  `SeedPitchJitter(world, seed)` makes the pitches reproducible.

`SoundEffect` carries the last two as `min_gap` and `pitch_spread` (reflected; JSON `"sound_effect": {"path", "min_gap",
"pitch_spread", "name"}`), and `Fire()` plays under them. `FindSound(world, name)` maps a name to a handle: the
`SoundEffect` entity's JSON `name`, else its entity name. Scripts get `FindSound(name)`,
`PlaySound(handle, pitch, volume)` and `PlaySoundOptions(handle, min_gap, pitch_spread)`.

## Music

`Music` is a streamed track (`loop`, `volume`) playing the music Asset of its `(UseMusic, music)` pair (backed by
`IAudioBackend::LoadMusic`). `MusicPlayback` starts it once, restarts it when the pair names another track, and applies
its volume every frame. The backend keeps its stream fed, so it plays on while a scene is paused, and on desktop through
a slow frame. A track shorter than two seconds has a short gap the first time it loops. Removing the component stops the track; destroying the
entity drops its pair, and the last pair going frees the track, so a scene owns its music by parenting the entity to
its root. The level JSON loader is `"music"` (`path`, `loop`, `volume`). A missing file or no audio device leaves the
handle at -1 and the system does nothing.

```cpp
world.entity("Music")
	.child_of(sceneRoot)
	.set<engine::audio::Music>({.loop = true, .volume = 0.5F})
	.add<engine::audio::UseMusic>(
		engine::assets::LoadMusic(world, engine::assets::ResolveAsset(world, "audio/mygame/music.ogg")));
```

## Mix

The `AudioMix` singleton holds each channel's master gain, 0..1 (default 1). `MusicPlayback` plays a track at
`Music::volume * music_gain` every frame, so `Music::volume` stays the track's own level (fade it there) and a gain
change reaches a playing track at once. `PlaySound` scales each play's volume by `effects_gain`. Every
file-based sound goes through `PlaySound`: `SoundEffect`, UI widget clicks and the `PlaySound` / `PlaySoundHandle` /
`PlaySoundOptions` script globals. The settings module writes the mix from the player's `AudioSettings`.

## Procedural audio

```
SynthSource   — interface: Render(std::span<float> out) fills mono f32 at kSynthSampleRate (48 kHz)
SynthParam    — game→audio continuous control (std::atomic<float> target)
SynthTrigger  — game→audio one-shot (atomic counter; fires between renders coalesce into one)
dsp/          — library-free building blocks: SineOsc, WhiteNoise, Biquad (RBJ LP/HP/BP),
                AdEnvelope, OnePole (control smoother)
```

`audio::StartSynth(world, source)` opens the stream and `audio::StopSynth(world)` closes it. There is one stream,
so mix all voices inside one `SynthSource`. The source must outlive `StopSynth`, which closing the world also
calls. Once that call returns, `Render()` is guaranteed not to be running. See `game/synth_scene.cpp` for a worked
example, reachable from the sandbox title screen ("Synth Demo").

```cpp
class Radio final : public engine::audio::SynthSource {
public:
	engine::audio::SynthParam pitchHz{440.0F};
	engine::audio::SynthTrigger click;

	void Render(std::span<float> out) noexcept override {
		const float target = pitchHz.Target(); // read controls once per render
		if (click.Consume()) {
			envelope_.Trigger();
		}
		for (float& s : out) {
			s = osc_.Next(glide_.Next(target), engine::audio::kSynthSampleRate) * envelope_.Next();
		}
	}
	// ...
};
```

### Rules for `Render()`

It runs on the audio thread on desktop, and on the main thread between frames on web. Inside it:

- **Never** lock, allocate, log, or call Flecs or the audio backend. `StopSynth` waits for a running render, so
  calling it from one never returns; a slow render drops out everything that is playing.
- Handle **any** frame count, including odd ones. Don't assume a block size.
- Read game input only through `SynthParam` / `SynthTrigger`, and smooth every
  continuous control with `OnePole`, or 60 Hz updates will zipper.
- Do setup math (`Biquad::LowPass`, `AdEnvelope::Configure`, `OnePole::Configure`) at init or on
  the game thread, not per sample.

The backend wraps each render in a Tracy zone, `Audio::SynthCallback`, in profiled builds.

### Web

Browsers start Web Audio suspended. miniaudio resumes it on `click`/`touchend`, and
`tools/wasm_audio_unlock.js` (`--pre-js`) adds `keydown`/`pointerdown`. The same script pauses audio while the page is
hidden, where the browser stops the game's frames. While audio is suspended, `Render()` isn't called, so don't assume
time advances.

All audio uses the ScriptProcessorNode path, with about 43 ms blocks and playback that can drop out on long frames.
AudioWorklets are deferred: they need cross-origin isolation, which GitHub Pages can't provide, and Asyncify. See
`docs/research/procedural-audio.md`.
