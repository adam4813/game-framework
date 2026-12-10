#include "window_module.hpp"

#include <flecs.h>

#include "engine/ecs/ecs.hpp"
#include "engine/scripting/scripting.hpp"
#include "window_backend.hpp"
#include "window_components.hpp"

namespace engine::window {

namespace {

// A script global `void name(bool wanted)` that writes one of the Window's requests.
void RegisterRequestForScripts(
	const flecs::world& world,
	const char* name,
	void (*write)(const flecs::world& world, bool wanted)
) {
	using scripting::ScriptValueType;
	scripting::RegisterGlobalFunctionForScripts(
		world,
		scripting::ScriptMethodSignature{
			.name = name,
			.return_type = ScriptValueType::MakeVoid(),
			.params = {{.type = ScriptValueType::MakeBool(), .by_reference = false, .name = "wanted"}},
		},
		[write](const scripting::ScriptCallContext& ctx, const flecs::world& w) { write(w, ctx.GetArgBool(0)); }
	);
}

} // namespace

WindowModule::WindowModule(const flecs::world& world) {
	world.component<FrameClock>().member<float>("dt").member<double>("time").member<int>("fps");
	world.component<Canvas>().member<int>("width").member<int>("height");
	world.component<AssetRoot>().member<std::string>("path");
	world.component<WindowState>().member<int>("width").member<int>("height").member<bool>("focused");

	world.component<FrameRateMode>()
		.constant("Capped", FrameRateMode::Capped)
		.constant("VSync", FrameRateMode::VSync)
		.constant("Uncapped", FrameRateMode::Uncapped);
	world.component<FrameRate>().member<FrameRateMode>("mode").member<int>("cap");
	world.component<WindowSettings>().member<bool>("fullscreen").member<FrameRate>("frame_rate");
	world.component<QuitRequest>().member<bool>("wanted");

	world.component<WindowResized>().member<int>("width").member<int>("height");
	world.component<FocusChanged>().member<bool>("focused");
	world.component<CursorLockChanged>().member<bool>("locked");
	world.component<CloseRequested>();

	const Window& window = *world.get<WindowRef>().ptr;
	const Canvas canvas = window.CanvasSize();
	world.set<FrameClock>({});
	world.set<Canvas>(canvas);
	world.set<AssetRoot>({.path = window.AssetDirectory()});
	// The window opens at the Canvas size; the first poll reports any difference as an event.
	world.set<WindowState>({.width = canvas.width, .height = canvas.height});
	world.set<WindowSettings>({});
	world.set<QuitRequest>({});

	scripting::RegisterSingletonForScripts(world, world.component<FrameClock>());
	scripting::RegisterSingletonForScripts(world, world.component<Canvas>());
	RegisterRequestForScripts(world, "SetFullscreen", [](const flecs::world& w, const bool wanted) {
		w.get_mut<WindowSettings>().fullscreen = wanted;
	});
	RegisterRequestForScripts(world, "SetQuit", [](const flecs::world& w, const bool wanted) {
		w.get_mut<QuitRequest>().wanted = wanted;
	});

	ecs::Log(world).info("[WindowModule] Registered the window's singletons and events");
}

} // namespace engine::window
