#include "raylib_backend.hpp"

#include <algorithm>
#include <atomic>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <raylib.h>

#include "engine/audio/synth_source.hpp"
#include "engine/platform/imgui/imgui_debug_ui.hpp"
#include "engine/platform/raylib/rl_imgui.hpp"
#include "engine/profiling/profiling.hpp"

namespace engine::platform {

namespace {

// Single-instance sound storage (one RaylibBackend per process). Keeps the
// raylib Sound type out of the header.
std::vector<Sound> g_sounds;
// Maps canonical path → sound handle; prevents re-loading the same file from disk.
std::unordered_map<std::string, int> g_sound_paths;
// Streamed music, stored the same way as sounds.
std::vector<Music> g_music;
std::unordered_map<std::string, int> g_music_paths;

// The procedural audio stream and the source it pulls from. raylib's AudioCallback carries no user
// pointer, so the static trampoline reaches the active source through this global.
constexpr unsigned int kSynthSampleBits = 32; // f32 samples
constexpr unsigned int kSynthChannels = 1;    // mono; raylib's mixer spreads it to the device's channels
AudioStream g_synth_stream{};
std::atomic<audio::SynthSource*> g_synth_source{nullptr};

// Runs on the audio thread under raylib's audio lock (on web: the main thread, between frames).
// Must not lock, allocate, log, or call raylib — see audio::SynthSource.
void SynthTrampoline(void* buffer, const unsigned int frames) {
	static constexpr profiling::ZoneSite
		kSite{.name = "Platform::SynthCallback", .function = __func__, .file = __FILE__, .line = __LINE__};
	profiling::StaticZone _zone{kSite};
	const std::span out{static_cast<float*>(buffer), frames};
	audio::SynthSource* source = g_synth_source.load(std::memory_order_acquire);
	if (source == nullptr) {
		std::ranges::fill(out, 0.0F);
		return;
	}
	source->Render(out);
}

// The debug UI: the ImGui overlay when compiled in (created with the backend), else the no-op base.
DebugUi g_null_debug_ui;
#ifdef ENGINE_DEBUG_UI
std::unique_ptr<ImGuiDebugUi> g_debug_ui;
#endif

} // namespace

RaylibBackend::RaylibBackend() {
	InitAudioDevice();
#ifdef ENGINE_DEBUG_UI
	g_debug_ui = std::make_unique<ImGuiDebugUi>();
	rlimgui::Setup();
#endif
}

RaylibBackend::~RaylibBackend() {
#ifdef ENGINE_DEBUG_UI
	rlimgui::Shutdown();
	g_debug_ui.reset();
#endif
	for (const Sound& s : g_sounds) {
		if (s.frameCount != 0) {
			::UnloadSound(s);
		}
	}
	g_sounds.clear();
	for (const Music& m : g_music) {
		if (m.frameCount != 0) {
			::UnloadMusicStream(m);
		}
	}
	g_music.clear();
	g_sound_paths.clear();
	g_music_paths.clear();
	StopSynth();
	CloseAudioDevice();
}

DebugUi& RaylibBackend::GetDebugUi() {
#ifdef ENGINE_DEBUG_UI
	if (g_debug_ui) {
		return *g_debug_ui;
	}
#endif
	return g_null_debug_ui;
}

int RaylibBackend::LoadSound(const std::string_view path) {
	if (!IsAudioDeviceReady()) {
		return -1;
	}
	const std::string key{path};
	if (const auto it = g_sound_paths.find(key); it != g_sound_paths.end()) {
		return it->second;
	}
	const Sound s = ::LoadSound(key.c_str());
	const int handle = static_cast<int>(g_sounds.size());
	g_sounds.push_back(s);
	g_sound_paths[key] = handle;
	return handle;
}

void RaylibBackend::PlaySound(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	::PlaySound(g_sounds[static_cast<std::size_t>(handle)]);
}

void RaylibBackend::UnloadSound(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	Sound& sound = g_sounds[static_cast<std::size_t>(handle)];
	if (sound.frameCount == 0) {
		return; // already unloaded
	}
	::UnloadSound(sound);
	sound.frameCount = 0;
	std::erase_if(g_sound_paths, [handle](const auto& kv) { return kv.second == handle; });
}

void RaylibBackend::SetSoundPitch(const int handle, const float pitch) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	if (const Sound& sound = g_sounds[static_cast<std::size_t>(handle)]; sound.frameCount != 0) {
		::SetSoundPitch(sound, pitch);
	}
}

void RaylibBackend::SetSoundVolume(const int handle, const float volume) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	if (const Sound& sound = g_sounds[static_cast<std::size_t>(handle)]; sound.frameCount != 0) {
		::SetSoundVolume(sound, volume);
	}
}

int RaylibBackend::LoadMusic(const std::string_view path) {
	if (!IsAudioDeviceReady()) {
		return -1;
	}
	const std::string key{path};
	if (const auto it = g_music_paths.find(key); it != g_music_paths.end()) {
		return it->second;
	}
	const Music m = ::LoadMusicStream(key.c_str());
	if (m.frameCount == 0) {
		return -1;
	}
	const int handle = static_cast<int>(g_music.size());
	g_music.push_back(m);
	g_music_paths[key] = handle;
	return handle;
}

void RaylibBackend::UnloadMusic(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	Music& music = g_music[static_cast<std::size_t>(handle)];
	if (music.frameCount == 0) {
		return; // already unloaded
	}
	::UnloadMusicStream(music);
	music.frameCount = 0;
	std::erase_if(g_music_paths, [handle](const auto& kv) { return kv.second == handle; });
}

void RaylibBackend::PlayMusic(const int handle, const bool loop) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	Music& music = g_music[static_cast<std::size_t>(handle)];
	if (music.frameCount == 0) {
		return;
	}
	music.looping = loop;
	::PlayMusicStream(music);
}

void RaylibBackend::StopMusic(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	if (const Music& music = g_music[static_cast<std::size_t>(handle)]; music.frameCount != 0) {
		::StopMusicStream(music);
	}
}

void RaylibBackend::UpdateMusic(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	if (const Music& music = g_music[static_cast<std::size_t>(handle)]; music.frameCount != 0) {
		::UpdateMusicStream(music);
	}
}

void RaylibBackend::SetMusicVolume(const int handle, const float volume) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	if (const Music& music = g_music[static_cast<std::size_t>(handle)]; music.frameCount != 0) {
		::SetMusicVolume(music, volume);
	}
}

// ── Procedural audio ──

void RaylibBackend::StartSynth(audio::SynthSource* source) {
	StopSynth();
	if (source == nullptr || !IsAudioDeviceReady()) {
		return;
	}
	// Publish the source before the stream can call back into it.
	g_synth_source.store(source, std::memory_order_release);
	g_synth_stream =
		LoadAudioStream(static_cast<unsigned int>(audio::kSynthSampleRate), kSynthSampleBits, kSynthChannels);
	if (!IsAudioStreamValid(g_synth_stream)) {
		g_synth_source.store(nullptr, std::memory_order_release);
		return;
	}
	SetAudioStreamCallback(g_synth_stream, SynthTrampoline);
	PlayAudioStream(g_synth_stream);
}

void RaylibBackend::StopSynth() {
	if (IsAudioStreamValid(g_synth_stream)) {
		StopAudioStream(g_synth_stream);
		// Unloading takes raylib's audio lock, so no callback is mid-flight once it returns.
		UnloadAudioStream(g_synth_stream);
		g_synth_stream = AudioStream{};
	}
	g_synth_source.store(nullptr, std::memory_order_release);
}

} // namespace engine::platform
