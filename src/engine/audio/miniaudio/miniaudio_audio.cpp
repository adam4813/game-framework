#include "miniaudio_audio.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

#include "engine/profiling/profiling.hpp"
#include "miniaudio_config.hpp"

namespace engine::audio {

namespace {

constexpr ma_uint32 kChannels = 2;
constexpr ma_uint32 kSampleRate = static_cast<ma_uint32>(kSynthSampleRate); // the synth is never resampled

// The level everything is mixed at. The games' volumes were set by ear with every centered sound at
// this gain, so changing it changes every game's loudness.
constexpr float kMasterGain = 0.6875F;

// Positional audio is off: every sound plays centered, as recorded.
constexpr ma_uint32 kSoundFlags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_DECODE;
constexpr ma_uint32 kMusicFlags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH | MA_SOUND_FLAG_STREAM;
constexpr ma_uint32 kSynthFlags = MA_SOUND_FLAG_NO_SPATIALIZATION | MA_SOUND_FLAG_NO_PITCH;

// An initialized ma_sound. miniaudio keeps pointers into it, so it lives on the heap. Freeing it waits until the audio
// thread has left it.
struct SoundDeleter {
	void operator()(ma_sound* sound) const {
		ma_sound_uninit(sound);
		delete sound;
	}
};
using SoundPtr = std::unique_ptr<ma_sound, SoundDeleter>;

// The sounds (or tracks) loaded so far. A handle is an index, never reused; an unloaded one is null.
class SoundBank {
public:
	// The handle `path` is loaded as, loading it with `flags` the first time; -1 when the file can't be read.
	int Load(ma_engine& engine, const std::string_view path, const ma_uint32 flags) {
		std::string key{path};
		if (const auto it = handles_.find(key); it != handles_.end()) {
			return it->second;
		}
		auto loading = std::make_unique<ma_sound>();
		if (ma_sound_init_from_file(&engine, key.c_str(), flags, nullptr, nullptr, loading.get()) != MA_SUCCESS) {
			return -1;
		}
		const int handle = static_cast<int>(sounds_.size());
		sounds_.emplace_back(loading.release());
		handles_.emplace(std::move(key), handle);
		return handle;
	}

	void Unload(const int handle) {
		if (Find(handle) == nullptr) {
			return;
		}
		sounds_[static_cast<std::size_t>(handle)].reset();
		std::erase_if(handles_, [handle](const auto& entry) { return entry.second == handle; });
	}

	// Null for a negative, unknown or unloaded handle.
	[[nodiscard]] ma_sound* Find(const int handle) const {
		if (handle < 0 || handle >= static_cast<int>(sounds_.size())) {
			return nullptr;
		}
		return sounds_[static_cast<std::size_t>(handle)].get();
	}

private:
	std::vector<SoundPtr> sounds_;
	std::unordered_map<std::string, int> handles_; // by path
};

// Plays `sound` from the start, whether it is stopped, finished or still playing. It is taken out of the mix while it
// is rewound (detaching waits for the audio thread to leave it): the audio thread marks a sound that has just ended as
// stopped, and would otherwise stop a replay that came at that moment.
void PlayFromStart(ma_engine& engine, ma_sound& sound) {
	ma_node_detach_output_bus(&sound, 0);
	ma_sound_stop(&sound);
	ma_data_source_seek_to_pcm_frame(ma_sound_get_data_source(&sound), 0);
	// Samples read ahead at the old position, which a seek leaves queued. miniaudio (0.11.26) has no call to drop them.
	sound.processingCacheFramesRemaining = 0;
	ma_sound_start(&sound);
	ma_node_attach_output_bus(&sound, 0, ma_engine_get_endpoint(&engine), 0);
}

// A ISynthSource as a miniaudio data source: endless mono f32 at kSynthSampleRate. miniaudio casts between this and its
// base, which therefore comes first.
struct SynthDataSource {
	ma_data_source_base base{};
	ISynthSource* source{nullptr};
};

// Runs on the audio thread (on the web: the main thread, between frames). Must not lock, allocate or log: see
// ISynthSource.
ma_result ReadSynth(ma_data_source* data_source, void* out, const ma_uint64 frames, ma_uint64* frames_read) {
	static constexpr profiling::ZoneSite
		kSite{.name = "Audio::SynthCallback", .function = __func__, .file = __FILE__, .line = __LINE__};
	profiling::StaticZone _zone{kSite};
	static_cast<SynthDataSource*>(data_source)
		->source->Render(std::span{static_cast<float*>(out), static_cast<std::size_t>(frames)});
	*frames_read = frames;
	return MA_SUCCESS;
}

ma_result SynthFormat(
	ma_data_source* /*data_source*/,
	ma_format* format,
	ma_uint32* channels,
	ma_uint32* sample_rate,
	ma_channel* channel_map,
	const std::size_t channel_map_size
) {
	*format = ma_format_f32;
	*channels = 1;
	*sample_rate = kSampleRate;
	ma_channel_map_init_standard(ma_standard_channel_map_default, channel_map, channel_map_size, 1);
	return MA_SUCCESS;
}

constexpr ma_data_source_vtable kSynthVtable{.onRead = ReadSynth, .onGetDataFormat = SynthFormat};

// A ISynthSource playing in the mix. Once destroyed, its Render() is guaranteed not to be running.
class SynthStream {
public:
	SynthStream(ma_engine& engine, ISynthSource& source) {
		data_.source = &source;
		ma_data_source_config config = ma_data_source_config_init();
		config.vtable = &kSynthVtable;
		ma_data_source_init(&config, &data_.base);

		auto loading = std::make_unique<ma_sound>();
		if (const ma_result result =
				ma_sound_init_from_data_source(&engine, &data_, kSynthFlags, nullptr, loading.get());
			result != MA_SUCCESS) {
			spdlog::error("[Audio] The synth stream didn't start: {}", ma_result_description(result));
			return;
		}
		sound_.reset(loading.release());
		ma_sound_start(sound_.get());
	}
	~SynthStream() {
		sound_.reset(); // before the data source it reads
		ma_data_source_uninit(&data_.base);
	}
	SynthStream(const SynthStream&) = delete;
	SynthStream& operator=(const SynthStream&) = delete;
	SynthStream(SynthStream&&) = delete;
	SynthStream& operator=(SynthStream&&) = delete;

private:
	SynthDataSource data_;
	SoundPtr sound_;
};

struct EngineDeleter {
	void operator()(ma_engine* engine) const {
		ma_engine_uninit(engine);
		delete engine;
	}
};

} // namespace

struct MiniaudioAudio::Impl {
	std::unique_ptr<ma_engine, EngineDeleter> engine; // first, so it outlives what plays in it
	SoundBank sounds;
	SoundBank music;
	std::unique_ptr<SynthStream> synth;
};

MiniaudioAudio::MiniaudioAudio(const Output output) {
	ma_engine_config config = ma_engine_config_init();
	config.channels = kChannels;
	config.sampleRate = kSampleRate;
	config.noDevice = output == Output::Offline ? MA_TRUE : MA_FALSE;

	auto opening = std::make_unique<ma_engine>();
	if (const ma_result result = ma_engine_init(&config, opening.get()); result != MA_SUCCESS) {
		spdlog::warn("[Audio] No audio device, playing nothing: {}", ma_result_description(result));
		return;
	}
	impl_ = std::make_unique<Impl>();
	impl_->engine.reset(opening.release());
	ma_engine_set_volume(impl_->engine.get(), kMasterGain);
	if (const ma_device* device = ma_engine_get_device(impl_->engine.get())) {
		spdlog::info(
			"[Audio] Playing on '{}' ({}), {} Hz",
			device->playback.name,
			ma_get_backend_name(device->pContext->backend),
			device->playback.internalSampleRate
		);
	}
}

MiniaudioAudio::~MiniaudioAudio() = default;

ma_sound* MiniaudioAudio::Sound(const int handle) const { return impl_ ? impl_->sounds.Find(handle) : nullptr; }

ma_sound* MiniaudioAudio::Track(const int handle) const { return impl_ ? impl_->music.Find(handle) : nullptr; }

// ── Sounds ──

int MiniaudioAudio::LoadSound(const std::string_view path) {
	return impl_ ? impl_->sounds.Load(*impl_->engine, path, kSoundFlags) : -1;
}

void MiniaudioAudio::UnloadSound(const int handle) {
	if (impl_) {
		impl_->sounds.Unload(handle);
	}
}

void MiniaudioAudio::PlaySound(const int handle) {
	if (ma_sound* sound = Sound(handle)) {
		PlayFromStart(*impl_->engine, *sound);
	}
}

void MiniaudioAudio::SetSoundPitch(const int handle, const float pitch) {
	if (ma_sound* sound = Sound(handle)) {
		ma_sound_set_pitch(sound, pitch);
	}
}

void MiniaudioAudio::SetSoundVolume(const int handle, const float volume) {
	if (ma_sound* sound = Sound(handle)) {
		ma_sound_set_volume(sound, volume);
	}
}

// ── Music ──

int MiniaudioAudio::LoadMusic(const std::string_view path) {
	return impl_ ? impl_->music.Load(*impl_->engine, path, kMusicFlags) : -1;
}

void MiniaudioAudio::UnloadMusic(const int handle) {
	if (impl_) {
		impl_->music.Unload(handle);
	}
}

void MiniaudioAudio::PlayMusic(const int handle, const bool loop) {
	if (ma_sound* track = Track(handle)) {
		ma_sound_set_looping(track, loop ? MA_TRUE : MA_FALSE);
		PlayFromStart(*impl_->engine, *track);
	}
}

void MiniaudioAudio::StopMusic(const int handle) {
	if (ma_sound* track = Track(handle)) {
		ma_sound_stop(track);
	}
}

void MiniaudioAudio::SetMusicVolume(const int handle, const float volume) {
	if (ma_sound* track = Track(handle)) {
		ma_sound_set_volume(track, volume);
	}
}

// ── Synth ──

void MiniaudioAudio::StartSynth(ISynthSource& source) {
	if (impl_) {
		impl_->synth.reset(); // the old source stops before the new one starts
		impl_->synth = std::make_unique<SynthStream>(*impl_->engine, source);
	}
}

void MiniaudioAudio::StopSynth() {
	if (impl_) {
		impl_->synth.reset();
	}
}

void MiniaudioAudio::Read(const std::span<float> frames) {
	if (!impl_) {
		std::ranges::fill(frames, 0.0F);
		return;
	}
	ma_engine_read_pcm_frames(impl_->engine.get(), frames.data(), frames.size() / kChannels, nullptr);
}

} // namespace engine::audio
