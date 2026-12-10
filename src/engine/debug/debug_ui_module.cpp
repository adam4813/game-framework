#include "debug_ui_module.hpp"

#include <format>

#include <flecs.h>

#include "engine/ecs/ecs_types.hpp"
#include "engine/platform/platform.hpp"
#include "engine/render/render.hpp"
#include "engine/window/window.hpp"
#include "system_stats_panel.hpp"

namespace engine::debug {

DebugUiModule::DebugUiModule(const flecs::world& world) {
	world.component<ecs::OnDebugUI>().add(flecs::Phase).add(flecs::DependsOn, world.component<ecs::OnUIFlush>());

	// Ends the debug UI's frame and attaches what it draws to the RenderFrame, for the Renderer to draw on top of
	// everything. Single-threaded (the default): ImGui's context is global and lives on the main thread.
	world.system("DebugUiFinish").kind<ecs::OnDebugUI>().run([](const flecs::iter& it) {
		it.world().get_mut<render::RenderFrame>().debug_ui =
			it.world().get<platform::PlatformRef>().ptr->GetDebugUi().FinishFrame();
	});

	world.system("EngineDebugPanel").kind(flecs::OnUpdate).run([](const flecs::iter& it) {
		auto& ui = it.world().get<platform::PlatformRef>().ptr->GetDebugUi();
		if (ui.BeginPanel("Engine")) {
			ui.Text(
				std::format("FPS: {}  ({:.2f} ms)", it.world().get<window::FrameClock>().fps, it.delta_time() * 1000.0f)
			);
			// it.world() is a stage inside a system; ecs_get_entities needs the real world.
			const ecs_world_t* world = ecs_get_world(it.world().c_ptr());
			ui.Text(std::format("Entities: {}", ecs_get_entities(world).alive_count));
		}
		ui.EndPanel();
	});

	RegisterSystemStatsPanel(world);
}

} // namespace engine::debug
