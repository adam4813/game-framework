#include "system_stats.hpp"

#include <algorithm>
#include <cmath>
#include <string_view>
#include <utility>

#include "profiling_components.hpp"
#include "profiling_module.hpp"
#include "profiling_trace.hpp"

namespace engine::profiling {

namespace {

// Severity thresholds.
constexpr double kSeverityFloorMs = 0.05;    // a window peaking below this is noise
constexpr double kSpikeFactor = 3.0;         // a peak this many times the average is a spike
constexpr double kVariableCoefficient = 0.5; // standard deviation over average above this is variable

double PerFrameMs(const double total_s, double& prev_total_s, const double frames, const bool seeded) {
	const double ms = seeded ? std::max(0.0, total_s - prev_total_s) / frames * 1000.0 : 0.0;
	prev_total_s = total_s;
	return ms;
}

void PushWorldStat(
	WorldStat& stat,
	const double total_s,
	const double frames,
	const bool seeded,
	const size_t history
) {
	stat.ms = PerFrameMs(total_s, stat.prev_total_s, frames, seeded);
	stat.history.Push(static_cast<float>(stat.ms), history);
}

struct ModuleInfo {
	std::string key;
	std::string display;
};

// The nearest ancestor tagged flecs::Module; systems outside any module (scene-local ones) are "(root)".
ModuleInfo ModuleOf(const flecs::entity entity) {
	for (flecs::entity parent = entity.parent(); parent; parent = parent.parent()) {
		if (parent.has(flecs::Module)) {
			return {std::string(parent.path().c_str()), std::string(parent.name().c_str())};
		}
	}
	return {"(root)", "(root)"};
}

// True when something reads the per-system plots: a profiler backend or the profiler's file output.
bool PlotsConsumed(const flecs::world& world) {
	if (IsTracing()) {
		return true;
	}
	const auto* config = world.try_get<ProfilerConfig>();
	return config != nullptr && config->file_enabled;
}

void WriteTelemetryLine(std::ofstream& file, const int64_t frame, const double world_time, const SystemTiming& timing) {
	file
		<< "{\"frame\":"
		<< frame
		<< ",\"t\":"
		<< world_time
		<< ",\"system\":\""
		<< timing.path
		<< "\",\"ms\":"
		<< timing.avg_ms
		<< ",\"entities\":"
		<< timing.entities
		<< ",\"tables\":"
		<< timing.tables
		<< "}\n";
}

// One sample of every system: world totals, each system's window, then telemetry and plots.
void Sample(
	const flecs::world& world,
	const flecs::query<>& systems,
	SystemStats& stats,
	StatsTelemetry& telemetry,
	ProfileStats& plots
) {
	// `world` may be a stage; the stats getters read world storage.
	const ecs_world_t* real = ecs_get_world(world.c_ptr());
	const ecs_world_info_t* info = ecs_get_world_info(real);
	BeginSample(
		stats,
		{
			.frame_count = info->frame_count_total,
			.frame_s = info->frame_time_total,
			.system_s = info->system_time_total,
			.merge_s = info->merge_time_total,
			.emit_s = info->emit_time_total,
			.observers_ran = info->observers_ran_total,
		}
	);

	const bool recording = telemetry.enabled && telemetry.file && telemetry.file->is_open();
	systems.each([&](const flecs::entity system) {
		ecs_system_stats_t raw = {};
		if (!ecs_system_stats_get(real, system.id(), &raw)) {
			return;
		}
		const int32_t t = raw.query.t;
		SystemTiming& timing = SampleSystem(
			stats,
			system.id(),
			raw.time_spent.counter.value[t],
			raw.query.matched_entity_count.gauge.avg[t],
			raw.query.matched_table_count.gauge.avg[t]
		);
		if (timing.name.empty()) {
			ModuleInfo module = ModuleOf(system);
			timing.name = system.name().c_str();
			timing.path = system.path().c_str();
			timing.flecs_internal = module.key.find("flecs") != std::string::npos;
			timing.module = std::move(module.display);
			timing.module_key = std::move(module.key);
		}

		if (recording) {
			WriteTelemetryLine(*telemetry.file, info->frame_count_total, info->world_time_total, timing);
		}
		if (!(stats.hide_flecs_internals && timing.flecs_internal)) {
			plots.Plot(timing.module, timing.name + ".ms", timing.avg_ms);
			plots.Plot(timing.module, timing.name + ".ent", timing.entities);
		}
	});
	EndSample(stats);

	if (recording) {
		telemetry.file->flush();
	}
}

} // namespace

void SampleWindow::Push(const float value, const size_t max_samples) {
	if (max_samples != capacity) {
		values.clear();
		head = 0;
		capacity = max_samples;
	}
	if (capacity == 0) {
		return;
	}
	if (values.size() < capacity) {
		values.push_back(value);
		return;
	}
	values[head] = value;
	head = (head + 1) % capacity;
}

double SampleWindow::Average() const {
	if (values.empty()) {
		return 0.0;
	}
	double sum = 0.0;
	for (const float value : values) {
		sum += value;
	}
	return sum / static_cast<double>(values.size());
}

double SampleWindow::Max() const {
	double peak = 0.0;
	for (const float value : values) {
		peak = std::max(peak, static_cast<double>(value));
	}
	return peak;
}

double SampleWindow::StdDev() const {
	if (values.empty()) {
		return 0.0;
	}
	const double avg = Average();
	double variance = 0.0;
	for (const float value : values) {
		const double diff = value - avg;
		variance += diff * diff;
	}
	return std::sqrt(variance / static_cast<double>(values.size()));
}

Severity ClassifyWindow(const SampleWindow& window) {
	const double avg = window.Average();
	const double peak = window.Max();
	if (window.values.size() < 2 || avg <= 0.0 || peak < kSeverityFloorMs) {
		return Severity::Steady;
	}
	if (peak > avg * kSpikeFactor) {
		return Severity::Spiking;
	}
	if (window.StdDev() / avg > kVariableCoefficient) {
		return Severity::Variable;
	}
	return Severity::Steady;
}

void BeginSample(SystemStats& stats, const WorldTotals& totals) {
	const bool seeded = stats.last_frame_count != 0;
	stats.frames = static_cast<double>(std::max<int64_t>(1, totals.frame_count - stats.last_frame_count));
	stats.last_frame_count = totals.frame_count;
	++stats.sample;

	const auto history = static_cast<size_t>(std::max(1, stats.world_history));
	WorldTimings& world = stats.world;
	PushWorldStat(world.frame, totals.frame_s, stats.frames, seeded, history);
	PushWorldStat(world.system, totals.system_s, stats.frames, seeded, history);
	PushWorldStat(world.merge, totals.merge_s, stats.frames, seeded, history);
	PushWorldStat(world.emit, totals.emit_s, stats.frames, seeded, history);
	const int64_t ran = seeded ? std::max<int64_t>(0, totals.observers_ran - world.prev_observers_ran) : 0;
	world.prev_observers_ran = totals.observers_ran;
	world.observers_ran = std::llround(static_cast<double>(ran) / stats.frames);
	world.observers_history.Push(static_cast<float>(world.observers_ran), history);
}

SystemTiming&
SampleSystem(SystemStats& stats, const uint64_t id, const double total_s, const double entities, const double tables) {
	const auto [found, inserted] = stats.systems.try_emplace(id);
	SystemTiming& timing = found->second;
	if (inserted) {
		timing.prev_total_s = total_s;
	}
	const double sample_ms = std::max(0.0, total_s - timing.prev_total_s) / stats.frames * 1000.0;
	timing.prev_total_s = total_s;
	timing.window.Push(static_cast<float>(sample_ms), static_cast<size_t>(std::max(1, stats.average_window)));
	timing.avg_ms = timing.window.Average();
	timing.severity = ClassifyWindow(timing.window);
	timing.entities = entities;
	timing.tables = tables;
	timing.sample = stats.sample;
	return timing;
}

void EndSample(SystemStats& stats) {
	std::erase_if(stats.systems, [&stats](const auto& entry) { return entry.second.sample != stats.sample; });
}

void SetTelemetryRecording(StatsTelemetry& telemetry, const bool enabled) {
	telemetry.enabled = enabled;
	if (enabled && (!telemetry.file || !telemetry.file->is_open())) {
		telemetry.file = std::make_shared<std::ofstream>(telemetry.path, std::ios::out | std::ios::trunc);
	}
}

void RegisterSystemStatsSampler(const flecs::world& world) {
	// Flecs accumulates per-system time only while system-time measurement is on, and the frame, merge and emit
	// totals only while frame-time measurement is.
	ecs_measure_system_time(world.c_ptr(), true);
	ecs_measure_frame_time(world.c_ptr(), true);

	world.component<SystemStats>();
	world.component<StatsTelemetry>();
	world.set<SystemStats>({});
	StatsTelemetry telemetry;
#ifdef PROFILE_LOGGING_ENABLED
	// Profiling builds record from frame 1.
	SetTelemetryRecording(telemetry, true);
#endif
	world.set<StatsTelemetry>(std::move(telemetry));

	const flecs::query<> systems = world.query_builder().with(flecs::System).build();
	// Samples only while something reads the result, so a game nobody is profiling pays nothing.
	RegisterStatsEmitter(world, "SystemStatsSample", [systems](const flecs::world& w, ProfileStats& plots) {
		auto& stats = w.get_mut<SystemStats>();
		auto& recorder = w.get_mut<StatsTelemetry>();
		const bool viewed = std::exchange(stats.viewed, false);
		if (!viewed && !recorder.enabled && !PlotsConsumed(w)) {
			return;
		}
		if (++stats.frame_counter < std::max(1, stats.refresh_frames)) {
			return;
		}
		stats.frame_counter = 0;
		Sample(w, systems, stats, recorder, plots);
	});
}

} // namespace engine::profiling
