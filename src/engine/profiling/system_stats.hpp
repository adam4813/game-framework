#pragma once

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <flecs.h>

// Per-system and world timing, sampled from Flecs' stats addon into the SystemStats singleton by the
// SystemStatsSample system, which no panel owns. Readers: the debug UI's System Stats panel, the JSONL telemetry
// (StatsTelemetry) and the per-system ProfileStats plots.
namespace engine::profiling {

// The last `capacity` samples, oldest first from Offset(). Stored as floats so a plot reads them in place.
struct SampleWindow {
	std::vector<float> values;
	size_t capacity{0};
	size_t head{0}; // the oldest sample once the window is full; the next one overwrites it

	// Append `value`, dropping the oldest past `max_samples`. A changed size starts the window over.
	void Push(float value, size_t max_samples);
	// Index of the oldest sample, for a plot that reads `values` as a ring.
	[[nodiscard]] size_t Offset() const { return values.size() < capacity ? 0 : head; }
	[[nodiscard]] double Average() const;
	[[nodiscard]] double Max() const;
	[[nodiscard]] double StdDev() const;
};

// How a system's window of samples behaves.
enum class Severity {
	Steady,   // neither below
	Variable, // standard deviation over half the average
	Spiking,  // a sample over three times the average
};

// Classify a window. Windows under two samples, or whose peak is under 0.05 ms, are Steady, so sub-millisecond
// jitter isn't flagged.
[[nodiscard]] Severity ClassifyWindow(const SampleWindow& window);

// One system's sampled timing. Time is CPU time summed over worker threads, per frame.
struct SystemTiming {
	std::string name;           // the system's own name
	std::string path;           // its full entity path, as the telemetry writes it
	std::string module;         // leaf name of the nearest flecs::Module above it, or "(root)"
	std::string module_key;     // that module's full path, or "(root)"
	bool flecs_internal{false}; // lives under one of flecs' own modules (pipeline, stats, rest, ...)

	double prev_total_s{0.0}; // cumulative time_spent at the last sample
	SampleWindow window;      // per-frame ms of the last `SystemStats::average_window` samples
	double avg_ms{0.0};       // the window's average, the value shown and recorded
	Severity severity{Severity::Steady};
	double entities{0.0}; // matched entities at the last sample
	double tables{0.0};   // matched tables at the last sample
	int64_t sample{0};    // SystemStats::sample when last sampled; older entries are gone systems
};

// One world total: its running sum and the per-frame ms since the previous sample.
struct WorldStat {
	double prev_total_s{0.0};
	double ms{0.0};
	SampleWindow history;
};

// The world's own per-frame work, which no system row shows. Merge time holds the observers that deferred commands
// fire, so a cascade of sets shows up there and in observers_ran.
struct WorldTimings {
	WorldStat frame;
	WorldStat system;
	WorldStat merge;
	WorldStat emit;
	int64_t prev_observers_ran{0}; // the world's running total at the last sample
	int64_t observers_ran{0};      // observer invocations per frame since the previous sample
	SampleWindow observers_history;
};

// The world's running totals at one moment (ecs_world_info_t), times in seconds.
struct WorldTotals {
	int64_t frame_count{0};
	double frame_s{0.0};
	double system_s{0.0};
	double merge_s{0.0};
	double emit_s{0.0};
	int64_t observers_ran{0};
};

// World singleton. Written by SystemStatsSample every `refresh_frames` frames while something reads it (the stats
// panel, telemetry, a profiler backend). Runtime state: not reflected.
struct SystemStats {
	// === Config ===
	int refresh_frames{5};           // frames between samples
	int average_window{10};          // samples in each system's rolling window
	int world_history{120};          // samples kept for each world total's graph
	bool hide_flecs_internals{true}; // drop flecs' own systems from plots and the panel (telemetry keeps them)

	// === Runtime ===
	bool viewed{false}; // a viewer drew from this since the last frame; set by the panel, cleared by the sampler
	int frame_counter{0};
	int64_t last_frame_count{0}; // world frame count at the last sample; 0 before the first
	double frames{1.0};          // frames the current sample spans
	int64_t sample{0};           // samples taken
	WorldTimings world;
	std::unordered_map<uint64_t, SystemTiming> systems; // by system entity id
};

// Start a sample from the world's totals: sets each world stat to its per-frame ms since the last sample and the
// frames the sample spans. The first sample only seeds the totals and reports zero, so the time before sampling
// began isn't shown as one frame.
void BeginSample(SystemStats& stats, const WorldTotals& totals);

// Record one system's cumulative time (seconds) and matched counts into the current sample. A system seen for the
// first time is seeded, so its first sample is zero rather than the time since startup. Returns its entry; a new one
// has empty names for the caller to fill.
SystemTiming& SampleSystem(SystemStats& stats, uint64_t id, double total_s, double entities, double tables);

// Finish a sample: drop the systems it didn't see (destroyed with their scene).
void EndSample(SystemStats& stats);

// World singleton: the JSONL telemetry recorder. While `enabled`, each sample appends one line per system to `file`
// (`{"frame","t","system","ms","entities","tables"}`), which tools/stats-viewer.html reads. The stream is a shared_ptr
// so the singleton stays copyable for Flecs.
struct StatsTelemetry {
	bool enabled{false};
	std::string path{"stats-telemetry.jsonl"};
	std::shared_ptr<std::ofstream> file;
};

// Start or stop recording; starting opens (and truncates) the file the first time.
void SetTelemetryRecording(StatsTelemetry& telemetry, bool enabled);

// Register SystemStats and StatsTelemetry, turn on Flecs' system and frame time measurement, and add the
// SystemStatsSample system (PostFrame). ProfilingModule calls it.
void RegisterSystemStatsSampler(const flecs::world& world);

} // namespace engine::profiling
