#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"
#include "engine/platform/debug_ui.hpp"
#include "engine/platform/gltf_clips.hpp"
#include "engine/platform/gltf_geometry.hpp"
#include "engine/platform/image_file.hpp"

namespace engine::audio {
class SynthSource;
} // namespace engine::audio

// What is left of the old Platform: audio and the debug UI, which leave for the modules that use them (render phase 1's
// Platform split, ADR 0001). The window is engine/window/. Implementations: RaylibBackend (platform/raylib/) and
// HeadlessPlatform (platform/headless_platform.hpp); a new pure virtual here must be added to both.
namespace engine::platform {

class Platform;

struct PlatformRef {
	Platform* ptr;
};

// How a texture is read between and past its texels. Default `int` underlying types: an image Asset's sampler is
// reflected, and the serializer reads 4 bytes for every enum.
enum class TextureFilter {
	Nearest,   // the nearest texel, no mip chain: low-res art stays crisp
	Linear,    // bilinear between the four nearest texels, no mip chain
	Mipmapped, // bilinear within the nearest mip level of a built mip chain, as a texture loaded from a file gets
};
enum class TextureWrap {
	Repeat, // past an edge the texture tiles
	Clamp,  // past an edge the edge texel stretches
};
struct TextureSampler {
	TextureFilter filter{TextureFilter::Nearest};
	TextureWrap wrap{TextureWrap::Repeat};

	bool operator==(const TextureSampler&) const = default;
};

class Platform {
public:
	virtual ~Platform() = default;

	// ── Debug UI ──
	// The immediate-mode debug overlay. Always valid: a no-op DebugUi when compiled out.
	[[nodiscard]] virtual DebugUi& GetDebugUi() = 0;

	// ── Audio ──
	virtual int LoadSound(std::string_view path) = 0; // returns handle, or -1
	virtual void UnloadSound(int handle) = 0;
	virtual void PlaySound(int handle) = 0;
	// Pitch (and speed) multiplier applied to the sound's next plays; 1 is unchanged.
	virtual void SetSoundPitch(int handle, float pitch) = 0;
	// Volume (0..1) applied to the sound's next plays; 1 is as recorded.
	virtual void SetSoundVolume(int handle, float volume) = 0;

	// Streamed music (one decoded chunk at a time, for long tracks). LoadMusic returns a handle or -1
	// and deduplicates by path. PlayMusic restarts the track from the start; `loop` makes it wrap.
	// UpdateMusic refills the stream's buffers and must be called every frame while it plays.
	// StopMusic and UnloadMusic with a bad handle are no-ops.
	virtual int LoadMusic(std::string_view path) = 0;
	virtual void UnloadMusic(int handle) = 0;
	virtual void PlayMusic(int handle, bool loop) = 0;
	virtual void StopMusic(int handle) = 0;
	virtual void UpdateMusic(int handle) = 0;
	virtual void SetMusicVolume(int handle, float volume) = 0; // 0..1

	// ── Procedural audio ──
	// Starts the single procedural output stream (mono f32 at audio::kSynthSampleRate), pulled by
	// the audio device straight from `source`->Render() on the audio thread. Replaces any running
	// source. `source` must outlive the matching StopSynth() (or the Platform's destruction); once StopSynth returns,
	// Render() is guaranteed not to be running. No-op when the audio device is unavailable.
	virtual void StartSynth(audio::SynthSource* source) = 0;
	virtual void StopSynth() = 0;
};

} // namespace engine::platform
