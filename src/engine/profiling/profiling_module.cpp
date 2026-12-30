#include "profiling_module.hpp"

#include <algorithm>
#include <fstream>
#include <utility>
#include <variant>

#include <flecs.h>

#include "engine/ecs/ecs.hpp"
#include "engine/spatial/spatial.hpp"
#include "profiling_components.hpp"
#include "profiling_trace.hpp"
#include "system_stats.hpp"

namespace engine::profiling {

flecs::entity RegisterStatsEmitter(
	const flecs::world& world,
	const char* system_name,
	std::function<void(const flecs::world&, ProfileStats&)> emit
) {
	// Dedicated stats entity owned by this emitter; flushed automatically by ProfilerFlush. Modules imported before
	// ProfilingModule (render, pathfinding) call this from their constructors, so register the type here too.
	world.component<ProfileStats>();
	const flecs::entity_t source = world.entity().set<ProfileStats>({}).id();
	return world.system(system_name)
		.kind(flecs::PostFrame)
		.run([source, emit = std::move(emit)](const flecs::iter& it) {
			auto* stats = it.stage().entity(source).try_get_mut<ProfileStats>();
			if (!stats) {
				return;
			}
			emit(it.stage(), *stats);
		});
}

ProfilingModule::ProfilingModule(const flecs::world& world) {
	// (1) Component registration. Unregistered types panic at first use (FLECS_CPP_NO_AUTO_REGISTRATION).
	// ProfilerConfig especially: it is opt-in (never set by default), but the flush still try_gets it.
	// No .member() reflection: both hold non-serializable runtime state
	// (std::vector<std::variant>, std::shared_ptr<std::ofstream>).
	world.component<ProfileStats>();
	world.component<ProfilerConfig>();

	// (2) Custom flush phase — runs after all PostFrame systems have pushed their entries,
	// so every producer (render, pathfinding, system stats, world) is seen in the same flush.
	const flecs::entity flush_phase = world.entity("ProfilerFlushPhase").add(flecs::Phase).depends_on(flecs::PostFrame);

	// (3) World ECS health metrics — dogfoods the same emitter helper modules use.
	// The per-frame times and observer runs are deltas of the world's running totals. Merge time holds the observers
	// that deferred commands fire, work no system's own time includes.
	struct WorldTotals {
		double frame{0.0};
		double system{0.0};
		double merge{0.0};
		double emit{0.0};
		int64_t observers_ran{0};
	};
	RegisterStatsEmitter(
		world,
		"WorldStatsEmit",
		[prev = WorldTotals{}](const flecs::world& w, ProfileStats& stats) mutable {
			const ecs_world_info_t* info = ecs_get_world_info(w.c_ptr());
			stats.Plot("World", "world.entities", static_cast<int64_t>(w.count<spatial::Transform>()));
			stats.Plot("World", "world.tables", static_cast<int64_t>(info->table_count));
			stats.Plot("World", "world.observers_ran", info->observers_ran_total - prev.observers_ran);
			prev.observers_ran = info->observers_ran_total;
			const auto plot_ms = [&stats](const char* name, const double total, double& last) {
				stats.Plot("World", name, std::max(0.0, total - last) * 1000.0);
				last = total;
			};
			plot_ms("world.frame_ms", info->frame_time_total, prev.frame);
			plot_ms("world.system_ms", info->system_time_total, prev.system);
			plot_ms("world.merge_ms", info->merge_time_total, prev.merge);
			plot_ms("world.emit_ms", info->emit_time_total, prev.emit);
		}
	);

	// (4) Per-system timing for the stats panel, the JSONL telemetry and the per-system plots.
	RegisterSystemStatsSampler(world);

	// (5) Flush: ProfileStats must be in the template so it appears as a parameter in .each().
	// Iterates every entity with ProfileStats, routes each entry to the backend via profiling::Plot
	// (which hides Tracy + the module filter) and/or the config file, then clears the list.
	// ProfilerConfig is read-only (try_get) since the world is readonly during iteration; the file is
	// opened by the OnSet observer below so it is ready before this (readonly) flush runs.
	std::ignore =
		world.system<ProfileStats>("ProfilerFlush")
			.kind(flush_phase)
			.each([](const flecs::iter& it, size_t, ProfileStats& stats) {
				if (stats.entries.empty()) {
					return;
				}

				const auto* cfg = it.stage().try_get<ProfilerConfig>();
				const bool file_out = cfg && cfg->file_enabled && cfg->file && cfg->file->is_open();

				for (const auto& entry : stats.entries) {
					std::visit([&](const auto& v) { profiling::Plot(entry.module_key, entry.name, v); }, entry.value);
					if (file_out) {
						std::visit(
							[&](const auto& v) {
								*cfg->file
									<< "{\"module\":\""
									<< entry.module_key
									<< "\",\"name\":\""
									<< entry.name
									<< "\",\"value\":"
									<< v
									<< "}\n";
							},
							entry.value
						);
					}
				}

				if (file_out) {
					cfg->file->flush();
				}
				stats.entries.clear();
			});

	// (6) Open the output file when ProfilerConfig is set — avoids lazy init inside the readonly flush.
	world.observer<ProfilerConfig>("ProfilerConfigSet").event(flecs::OnSet).each([](ProfilerConfig& cfg) {
		if (cfg.file_enabled && (!cfg.file || !cfg.file->is_open())) {
			cfg.file = std::make_shared<std::ofstream>(cfg.file_path, std::ios::app);
		}
	});

	ecs::Log(world).info("[ProfilingModule] Registered profiling systems");
}

} // namespace engine::profiling
