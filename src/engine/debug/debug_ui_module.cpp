#include "debug_ui_module.hpp"

#include <format>

#include <flecs.h>

#include "debug_ui_backend.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/render/render.hpp"
#include "engine/window/window.hpp"
#include "gpu_timings_panel.hpp"
#include "system_stats_panel.hpp"

namespace engine::debug {

DebugUiModule::DebugUiModule(const flecs::world& world) {
	// No backend set before import: the null adapter, until RunApp sets the build's.
	if (!ecs::HasSingleton<DebugUiSingleton>(world)) {
		SetBackend(world, nullptr);
	}

	world.component<ecs::OnDebugUI>().add(flecs::Phase).add(flecs::DependsOn, world.component<ecs::OnUIFlush>());

	// Ends the debug UI's frame and attaches what it draws to the RenderFrame, for the Renderer to draw on top of
	// everything. Single-threaded (the default): ImGui's context is global and lives on the main thread.
	world.system("DebugUiFinish").kind<ecs::OnDebugUI>().run([](const flecs::iter& it) {
		it.stage().get_mut<render::RenderFrame>().debug_ui = GetDebugUi(it.stage()).FinishFrame();
	});

	world.system("EngineDebugPanel").kind(flecs::OnUpdate).run([](const flecs::iter& it) {
		auto& ui = GetDebugUi(it.stage());
		if (ui.BeginPanel("Engine")) {
			ui.Text(
				std::format("FPS: {}  ({:.2f} ms)", it.stage().get<window::FrameClock>().fps, it.delta_time() * 1000.0f)
			);
			// ecs_get_entities reads world storage, so it takes the real world, not the stage.
			ui.Text(std::format("Entities: {}", ecs_get_entities(it.world().c_ptr()).alive_count));
		}
		ui.EndPanel();
	});

	RegisterSystemStatsPanel(world);
#ifdef ENGINE_DEBUG_UI
	RegisterGpuTimingsPanel(world); // a debug tool: a shipped build has no panel
#endif
}

} // namespace engine::debug
