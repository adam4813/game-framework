#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <glm/glm.hpp>

#include "engine/core/core.hpp"
#include "engine/input/input.hpp"
#include "engine/platform/debug_ui.hpp"
#include "engine/platform/gltf_clips.hpp"
#include "engine/platform/gltf_geometry.hpp"
#include "engine/platform/image_file.hpp"

namespace engine::audio {
class SynthSource;
} // namespace engine::audio

// Platform abstraction: the window, audio and the debug UI's widgets, so game logic stays engine-agnostic.
// Drawing isn't here: the Renderer draws the whole Frame (render/renderer.hpp, ADR 0010). Implementations: RaylibBackend
// (platform/raylib/) and HeadlessPlatform (platform/headless_platform.hpp, no window: servers, tools, tests); a new pure
// virtual here must be added to both. The rest leaves for the modules that use it (render phase 1's Platform split).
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

// How a windowed Platform paces Frames, set apart from the simulation's Tick rate (fixed_step::FixedStepConfig): the
// Frame rate is how often the game renders, never how fast it simulates.
enum class FrameRateMode {
	Capped,   // at most `cap` Frames per second
	VSync,    // one Frame per display refresh
	Uncapped, // as fast as the machine allows
};

struct FrameRate {
	FrameRateMode mode{FrameRateMode::Capped};
	// Frames per second; read only when mode is Capped.
	int cap{60};
};

class Platform {
public:
	using Rect = core::Rect;
	using Rgba = core::Rgba;
	virtual ~Platform() = default;

	// ── Lifecycle ──
	virtual void Init(int width, int height, std::string_view title) = 0;
	[[nodiscard]] virtual bool ShouldClose() const = 0;
	virtual void Shutdown() = 0;
	// True when this Platform has a window. A headless Platform (a server world, the tests) returns false, so code
	// that sets up rendering-only state can skip it.
	[[nodiscard]] virtual bool HasWindow() const = 0;
	// The logical canvas size the game draws on, fixed at Init. The window can be resized, maximized or made
	// fullscreen; the backend scales the canvas to fit it (letterboxed) and maps the mouse back to canvas pixels.
	[[nodiscard]] virtual int Width() const = 0;
	[[nodiscard]] virtual int Height() const = 0;
	// Fullscreen on or off. Desktop uses a borderless window over the whole monitor.
	virtual void SetFullscreen(bool fullscreen) = 0;
	[[nodiscard]] virtual bool IsFullscreen() const = 0;
	[[nodiscard]] virtual float DeltaTime() const = 0;
	[[nodiscard]] virtual double Time() const = 0;
	[[nodiscard]] virtual std::string AssetDirectory() const = 0;
	// Frames-per-second over a recent window, for render-stat overlays.
	[[nodiscard]] virtual int Fps() const = 0;
	// Sets how Frames are paced. Init starts at FrameRate{} (capped at 60). In a browser the page's animation frame
	// always paces Frames, so VSync and Uncapped are the same there and a cap can only lower the rate.
	virtual void SetFrameRate(const FrameRate& rate) = 0;

	// ── Frame ──
	// Opens the Frame, before the world runs: polls the window's events, applies the cursor lock the game asked for,
	// opens the debug UI's frame, and returns this Frame's input with the lock the window actually holds. App::Tick
	// stores it as the InputSample singleton. A headless Platform returns an empty sample.
	[[nodiscard]] virtual input::InputSample BeginFrame(const input::CursorLock& cursor_lock) = 0;
	// Shows the Frame: presents the Canvas the Renderer drew, scaled to the window. Called after Renderer::Render.
	virtual void EndFrame() = 0;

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
	// source. `source` must outlive the matching StopSynth() (or Shutdown); once StopSynth returns,
	// Render() is guaranteed not to be running. No-op when the audio device is unavailable.
	virtual void StartSynth(audio::SynthSource* source) = 0;
	virtual void StopSynth() = 0;
};

} // namespace engine::platform
