#include "system_stats_panel.hpp"

#include <algorithm>
#include <bit>
#include <format>
#include <map>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/core.hpp"
#include "engine/debug/debug.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/profiling/profiling.hpp"
#include "engine/render/render.hpp"
#include "engine/window/window.hpp"

namespace engine::dev_panels {

namespace {

using profiling::SampleWindow;
using profiling::Severity;
using profiling::SystemStats;
using profiling::SystemTiming;

// Opens below the Engine panel (ImGui's default spot, 60,60), tall enough for the systems table.
constexpr core::Rect kPanelRect{.x = 20.0f, .y = 130.0f, .w = 560.0f, .h = 560.0f};
constexpr float kWorldGraphHeight = 28.0f;
constexpr float kSparklineHeight = 14.0f;
constexpr float kAtlasPictureSize = 384.0f;
constexpr float kValueColumnWidth = 70.0f;
constexpr float kGraphColumnWidth = 160.0f;

// Columns of the systems table, in order.
enum SystemColumn { kNameColumn, kMsColumn, kEntitiesColumn, kHistoryColumn };

core::Rgba SeverityColor(const Severity severity) {
	switch (severity) {
	case Severity::Spiking: return core::colors::Hazard;
	case Severity::Variable: return core::colors::Boost;
	default: return core::colors::Text;
	}
}

// "1.2k" / "3.4M", so entity counts stay narrow.
std::string CompactCount(const double count) {
	if (count >= 1'000'000.0) {
		return std::format("{:.1f}M", count / 1'000'000.0);
	}
	if (count >= 1'000.0) {
		return std::format("{:.1f}k", count / 1'000.0);
	}
	return std::format("{:.0f}", count);
}

struct SystemRow {
	std::string_view name;
	double ms{0.0};
	double entities{0.0};
	const SystemTiming* timing{nullptr};
};

// A module rollup: its systems' summed time and entities, and the worst severity among them.
struct ModuleRow {
	std::string_view name;
	std::string_view key;
	double ms{0.0};
	double entities{0.0};
	Severity worst{Severity::Steady};
	std::vector<SystemRow> systems;
};

std::vector<ModuleRow> GroupByModule(const SystemStats& stats) {
	std::map<std::string_view, ModuleRow> modules;
	for (const SystemTiming& timing : stats.systems | std::views::values) {
		if (stats.hide_flecs_internals && timing.flecs_internal) {
			continue;
		}
		ModuleRow& module = modules[timing.module_key];
		module.name = timing.module;
		module.key = timing.module_key;
		module.ms += timing.avg_ms;
		module.entities += timing.entities;
		module.worst = std::max(module.worst, timing.severity);
		module.systems.push_back(
			{.name = timing.name, .ms = timing.avg_ms, .entities = timing.entities, .timing = &timing}
		);
	}
	std::vector<ModuleRow> rows;
	rows.reserve(modules.size());
	for (ModuleRow& module : modules | std::views::values) {
		rows.push_back(std::move(module));
	}
	return rows;
}

// Order rows by the column the user clicked; name ascending when no column is picked.
template<typename Row>
void SortRows(std::vector<Row>& rows, const debug::IDebugUiBackend::TableSort sort) {
	std::ranges::stable_sort(rows, [sort](const Row& a, const Row& b) {
		switch (sort.column) {
		case kMsColumn: return sort.descending ? a.ms > b.ms : a.ms < b.ms;
		case kEntitiesColumn: return sort.descending ? a.entities > b.entities : a.entities < b.entities;
		default: return sort.descending ? a.name > b.name : a.name < b.name;
		}
	});
}

void Sparkline(debug::IDebugUiBackend& ui, const SampleWindow& window, const float height) {
	ui.PlotLines("##history", window.values, window.Offset(), {}, height);
}

void DrawWorld(debug::IDebugUiBackend& ui, const SystemStats& stats) {
	if (!ui.BeginTable("world", 3, false)) {
		return;
	}
	ui.TableSetupColumn("world", 0.0f, false);
	ui.TableSetupColumn("per frame", kValueColumnWidth, false);
	ui.TableSetupColumn(std::format("last {} samples", stats.world_history), kGraphColumnWidth, false);
	ui.TableHeadersRow();
	const auto row = [&ui](const std::string_view label, const std::string& value, const SampleWindow& history) {
		ui.TableNextRow();
		ui.TableNextColumn();
		ui.Text(label);
		ui.TableNextColumn();
		ui.Text(value);
		ui.TableNextColumn();
		ui.PushId(label);
		Sparkline(ui, history, kWorldGraphHeight);
		ui.PopId();
	};
	const profiling::WorldTimings& world = stats.world;
	row("frame ms", std::format("{:.2f}", world.frame.ms), world.frame.history);
	row("system ms", std::format("{:.2f}", world.system.ms), world.system.history);
	row("merge ms", std::format("{:.2f}", world.merge.ms), world.merge.history);
	row("emit ms", std::format("{:.2f}", world.emit.ms), world.emit.history);
	row("observer runs", CompactCount(static_cast<double>(world.observers_ran)), world.observers_history);
	ui.EndTable();
}

// Live edits of the level's PostProcess, and the view to judge them by. A level that authored none gets one on the first
// edit; like an authored one, it goes with its scene.
void DrawPostProcess(debug::IDebugUiBackend& ui, const flecs::world& world) {
	if (!ecs::HasSingleton<render::ExposureDebug>(world)) {
		return;
	}
	ui.Checkbox("False color", world.get_mut<render::ExposureDebug>().false_color);
	ui.Tooltip(
		"Colors the 3D picture by its exposed light, in stops from middle gray:\n"
		"purple under -6, blue to -4, cyan to -2, dark gray to -0.5, green around 0,\n"
		"light gray to +2, yellow to +4, orange to +6, red above"
	);
	const auto* authored = world.try_get<render::PostProcess>();
	render::PostProcess post = authored != nullptr ? *authored : render::PostProcess{};
	bool edited = ui.SliderFloat("Exposure (EV)", post.exposure, -render::kMaxExposure, render::kMaxExposure);
	ui.Tooltip("PostProcess.exposure, until the scene is left. Keep a value by writing it to the level's post_process");
	edited |= ui.SliderFloat("Tone desaturation", post.tone_desaturation, 0.0F, 1.0F);
	ui.Tooltip("PostProcess.tone_desaturation: how far light too bright for the screen moves toward white");
	edited |= ui.SliderFloat("Bloom", post.bloom, 0.0F, 1.0F);
	ui.Tooltip("PostProcess.bloom: the share of the picture's light that is spread around it. 0 costs nothing");
	if (edited) {
		world.set<render::PostProcess>(post);
	}
}

// What the Renderer did in the last Frame, when the render module is present.
void DrawRenderStats(debug::IDebugUiBackend& ui, const flecs::world& world) {
	if (!ecs::HasSingleton<render::RenderStats>(world)) {
		return;
	}
	const auto& stats = world.get<render::RenderStats>();
	const int fps = world.get<window::FrameClock>().fps;
	if (!stats.gpu_name.empty()) {
		ui.Text(std::format("GPU: {}{}", stats.gpu_name, stats.gpu_software ? " (software, slow)" : ""));
	}
	ui.Text(
		std::format(
			"FPS {}   batched {}  culled {}   draws {}  inst {}",
			fps,
			stats.batched,
			stats.culled,
			stats.draw_calls,
			stats.instances
		)
	);
	ui.Text(
		std::format(
			"render CPU: grp {:.2f}  draw {:.2f} ms   skins posed {}",
			stats.group_ms,
			stats.draw_ms,
			stats.skins_posed
		)
	);
	ui.Text(std::format("shadow maps: {}   light tiles redrawn {}", stats.shadow_views, stats.shadow_tiles_drawn));
	ui.Tooltip(
		"A point or spot light's maps are drawn again only when something in them changed; the sun's every Frame"
	);
	DrawPostProcess(ui, world);
	if (ecs::HasSingleton<render::RenderSettings>(world)) {
		auto& settings = world.get_mut<render::RenderSettings>();
		if (bool msaa = render::MsaaSamples(settings.msaa_samples) > 1; ui.Checkbox("4x MSAA", msaa)) {
			settings.msaa_samples = msaa ? render::kMsaaSamples : render::kMsaaOff;
		}
		ui.Tooltip("RenderSettings.msaa_samples: the WebGPU Renderer rebuilds its targets when it changes");
		ui.Checkbox("Depth prepass", settings.depth_prepass);
		ui.Tooltip("RenderSettings.depth_prepass: draws opaque depth first. Compare the rows in GPU Timings");
		ui.SliderInt("Shadow cascades", settings.shadow_cascades, 1, render::kMaxShadowCascades);
		ui.Tooltip("RenderSettings.shadow_cascades: shadow maps the sun's shadows are split over by distance");
		// In powers of two: dragging through every size would remake the maps each Frame.
		int size_power = std::bit_width(render::ShadowMapSize(settings.shadow_map_size)) - 1;
		if (ui.SliderInt(
				"Shadow map size (2^n)",
				size_power,
				std::bit_width(static_cast<uint32_t>(render::kMinShadowMapSize)) - 1,
				std::bit_width(static_cast<uint32_t>(render::kMaxShadowMapSize)) - 1
			)) {
			settings.shadow_map_size = 1 << size_power;
		}
		ui.Tooltip("RenderSettings.shadow_map_size: texels along each side of a shadow map");
		int atlas_power = std::bit_width(render::ShadowAtlasSize(settings.shadow_atlas_size)) - 1;
		if (ui.SliderInt(
				"Shadow atlas size (2^n)",
				atlas_power,
				std::bit_width(static_cast<uint32_t>(render::kMinShadowAtlasSize)) - 1,
				std::bit_width(static_cast<uint32_t>(render::kMaxShadowAtlasSize)) - 1
			)) {
			settings.shadow_atlas_size = 1 << atlas_power;
		}
		ui.Tooltip(
			"RenderSettings.shadow_atlas_size: texels along each side of the point and spot lights' shadow atlas"
		);
		ui.SliderInt("Shadowed lights", settings.max_shadowed_lights, 0, render::kMaxShadowedLights);
		ui.Tooltip(
			"RenderSettings.max_shadowed_lights: how many point and spot lights cast shadows, the most important in "
			"view"
		);
	}
	if (ecs::HasSingleton<render::ShadowDebug>(world)) {
		auto& shadows = world.get_mut<render::ShadowDebug>();
		ui.Checkbox("Color by cascade", shadows.color_cascades);
		ui.Tooltip("Tints lit surfaces by the shadow map they read: red is the nearest, then green, blue and yellow");
		ui.SameLine();
		ui.Checkbox("Shadow frustums", shadows.draw_frustums);
		ui.Tooltip("Outlines what each shadow map holds. GPU Timings has 'sun shadows' and 'shadow atlas'");
		ui.SameLine();
		ui.Checkbox("Shadow atlas", shadows.show_atlas);
		ui.Tooltip("Shows the point and spot lights' shadow maps: bright is near the light, blue is empty");
		if (shadows.show_atlas) ui.Image(debug::DebugImage::ShadowAtlas, glm::vec2{kAtlasPictureSize});
	}
	if (stats.lights > 0) {
		ui.Text(
			std::format(
				"lights {}   visible {}  dropped {}   cluster {:.2f} ms",
				stats.lights,
				stats.lights_visible,
				stats.lights_dropped,
				stats.light_cluster_ms
			)
		);
	}
}

void DrawSystemRow(debug::IDebugUiBackend& ui, const SystemRow& row) {
	ui.TableNextRow();
	ui.TableNextColumn();
	ui.Text(row.name);
	ui.TableNextColumn();
	ui.TextColored(SeverityColor(row.timing->severity), std::format("{:.3f}", row.ms));
	ui.TableNextColumn();
	ui.Text(CompactCount(row.entities));
	ui.TableNextColumn();
	ui.PushId(row.timing->path);
	Sparkline(ui, row.timing->window, kSparklineHeight);
	ui.PopId();
}

void DrawSystems(debug::IDebugUiBackend& ui, const SystemStats& stats) {
	if (!ui.BeginTable("systems", 4, true)) {
		return;
	}
	ui.TableSetupColumn("module / system", 0.0f, true);
	ui.TableSetupColumn("ms", kValueColumnWidth, true);
	ui.TableSetupColumn("entities", kValueColumnWidth, true);
	ui.TableSetupColumn("history", kGraphColumnWidth, false);
	ui.TableHeadersRow();

	const debug::IDebugUiBackend::TableSort sort = ui.TableSorting();
	std::vector<ModuleRow> modules = GroupByModule(stats);
	SortRows(modules, sort);
	for (ModuleRow& module : modules) {
		ui.TableNextRow();
		ui.TableNextColumn();
		// "###" keys the node's open state on the module path alone, so it survives a change in the count.
		const bool open = ui.TreeNode(std::format("{} ({})###{}", module.name, module.systems.size(), module.key));
		ui.TableNextColumn();
		ui.TextColored(SeverityColor(module.worst), std::format("{:.3f}", module.ms));
		ui.TableNextColumn();
		ui.Text(CompactCount(module.entities));
		ui.TableNextColumn();
		if (!open) {
			continue;
		}
		SortRows(module.systems, sort);
		for (const SystemRow& row : module.systems) {
			DrawSystemRow(ui, row);
		}
		ui.TreePop();
	}
	ui.EndTable();
}

} // namespace

void RegisterSystemStatsPanel(const flecs::world& world) {
	// Single-threaded (the default): ImGui's context is global. The declared write has a level's first PostProcess, which
	// is queued, land before extraction reads it, so the edit shows this Frame.
	world.system("SystemStatsPanel").kind(flecs::OnUpdate).write<render::PostProcess>().run([](const flecs::iter& it) {
		const flecs::world world = it.stage();
		if (!ecs::HasSingleton<SystemStats>(world)) {
			return;
		}
		auto& ui = debug::GetDebugUi(world);
		ui.SetNextPanelRect(kPanelRect);
		if (ui.BeginPanel("System Stats")) {
			auto& stats = world.get_mut<SystemStats>();
			stats.viewed = true;

			auto& telemetry = world.get_mut<profiling::StatsTelemetry>();
			if (bool recording = telemetry.enabled; ui.Checkbox("Record telemetry", recording)) {
				profiling::SetTelemetryRecording(telemetry, recording);
			}
			ui.Tooltip(
				std::format("Appends every sample to {} (read it with tools/stats-viewer.html)", telemetry.path)
			);
			ui.SameLine();
			ui.Checkbox("Hide flecs internals", stats.hide_flecs_internals);

			DrawWorld(ui, stats);
			DrawRenderStats(ui, world);
			ui.Separator();
			DrawSystems(ui, stats);
		}
		ui.EndPanel();
	});
}

} // namespace engine::dev_panels
