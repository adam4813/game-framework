#include "debug_ui_module.hpp"

#include <flecs.h>

#include "debug_ui_backend.hpp"
#include "engine/ecs/ecs.hpp"
#include "engine/input/input.hpp"

namespace engine::debug {

DebugUiModule::DebugUiModule(flecs::world& world) {
	world.import<input::InputModule>(); // DebugUiCapture
	// No backend set before import: the null adapter, until RunApp sets the build's.
	if (!ecs::HasSingleton<DebugUiSingleton>(world)) {
		SetBackend(world, nullptr);
	}

	world.component<ecs::OnDebugUI>().add(flecs::Phase).add(flecs::DependsOn, world.component<ecs::OnUIFlush>());

	// PreFrame, the phase before InputPoll's, so what the debug UI captured this Frame is withheld this Frame.
	world.system("DebugUiReportCapture")
		.kind(flecs::PreFrame)
		.run([](const flecs::iter& it) {
			const auto& ui = GetDebugUi(it.stage());
			it.stage().get_mut<input::DebugUiCapture>() = {
				.mouse = ui.CapturesMouse(),
				.keyboard = ui.CapturesKeyboard(),
			};
		})
		.add<ecs::FrameSample>();
}

} // namespace engine::debug
