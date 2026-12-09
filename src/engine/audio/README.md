# Audio Module

Two kinds of audio, both behind `Platform`:

- **File-based**: `SoundEffect` / `Music` components, each naming a sound / music Asset (ADR 0012) through a
  `(UseSound, sound)` / `(UseMusic, music)` pair, and played by the `SoundEffectPlayback` and `MusicPlayback` systems.
  The module loads an Asset's file when a pair first names it (`LoadUsedSound` / `LoadUsedMusic`), keeps the
  platform handle on the Asset (`SoundHandle` / `MusicHandle`), and unloads it with the Asset (`UnloadSound` /
  `UnloadMusic`). `SoundHandleOf(e)` / `MusicHandleOf(e)` read an entity's handle; scripts get `GetSound(e)` /
  `SetSound(e, path)` and `GetMusic(e)` / `SetMusic(e, path)`.
- **Procedural**: one synthesised stream that the platform pulls from a `SynthSource` on the
  audio thread.

## Play options

`audio::PlaySound(world, handle, {.min_gap, .pitch_spread})` plays a loaded handle under options, and returns false
when nothing played (a negative handle, or a play inside the gap).

- `min_gap`: seconds of world time between plays of the same handle. A sound fired many times in a frame plays once.
- `pitch_spread`: each play's pitch is drawn from 1 +/- the spread. The draw comes from a stream of its own
  (`AudioPlayState::pitch_rng`), never `ecs::RngState`, so adding a sound never shifts a gameplay roll.
  `SeedPitchJitter(world, seed)` makes the pitches reproducible.

`SoundEffect` carries both as `min_gap` and `pitch_spread` (reflected; JSON `"sound_effect": {"path", "min_gap",
"pitch_spread", "name"}`), and `Fire()` plays under them. `FindSound(world, name)` maps a name to a handle: the
`SoundEffect` entity's JSON `name`, else its entity name. Scripts get `FindSound(name)` and
`PlaySoundOptions(handle, min_gap, pitch_spread)`.

## Music

`Music` is a streamed track (`loop`, `volume`) playing the music Asset of its `(UseMusic, music)` pair (backed by
`Platform::LoadMusic`). `MusicPlayback` starts it once, restarts it when the pair names another track, and refills its
stream every frame, so it keeps playing while a scene is paused. Removing the component stops the track; destroying the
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
change reaches a playing track at once. `PlaySound` sets a sound's volume to `effects_gain` before each play. Every
file-based sound goes through `PlaySound`: `SoundEffect`, UI widget clicks and the `PlaySoundHandle` /
`PlaySoundOptions` script globals. The settings module writes the mix from the player's `AudioSettings`.

## Procedural audio

```
SynthSource   — interface: Render(std::span<float> out) fills mono f32 at kSynthSampleRate (48 kHz)
SynthParam    — game→audio continuous control (std::atomic<float> target)
SynthTrigger  — game→audio one-shot (atomic counter; fires between renders coalesce into one)
dsp/          — raylib-free building blocks: SineOsc, WhiteNoise, Biquad (RBJ LP/HP/BP),
                AdEnvelope, OnePole (control smoother)
```

`Platform::StartSynth(source)` opens the stream and `StopSynth()` closes it. There is one stream,
so mix all voices inside one `SynthSource`. The source must outlive `StopSynth()`. Once that call
returns, `Render()` is guaranteed not to be running. See `game/synth_scene.cpp` for a worked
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

It runs on the audio thread (desktop) while raylib's global audio lock is held, and on the main
thread between frames on web. Inside it:

- **Never** lock, allocate, log, or call raylib or Flecs. A raylib audio call self-deadlocks;
  a slow render also stalls every `PlaySound` on the game thread.
- Handle **any** frame count, including odd ones. Don't assume a block size.
- Read game input only through `SynthParam` / `SynthTrigger`, and smooth every
  continuous control with `OnePole`, or 60 Hz updates will zipper.
- Do setup math (`Biquad::LowPass`, `AdEnvelope::Configure`, `OnePole::Configure`) at init or on
  the game thread, not per sample.

The backend wraps each render in a Tracy zone, `Platform::SynthCallback`, in profiled builds.

### Web

Browsers start Web Audio suspended. miniaudio resumes it on `click`/`touchend`, and
`tools/wasm_audio_unlock.js` (`--pre-js`) adds `keydown`/`pointerdown`. While audio is suspended,
`Render()` isn't called, so don't assume time advances.

The stream uses the ScriptProcessorNode path, with about 43 ms blocks and playback that can
drop out on long frames. AudioWorklets are deferred: they need cross-origin isolation (which
GitHub Pages can't provide) and either a patched raylib port or our own miniaudio device. See
`docs/research/procedural-audio.md`.
