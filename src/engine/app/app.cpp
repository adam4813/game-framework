#include "app.hpp"

#include "engine/core/core.hpp"
#include "engine/engine_context.hpp"
#include "engine/fixed_step/fixed_step.hpp"
#include "engine/platform/platform.hpp"
#include "engine/render/render.hpp"
#include "engine/window/window.hpp"

namespace engine {

App::App(EngineContext* context) : context_(context) {}

App::~App() = default;

void App::Tick() const {
	auto& world = *context_->GetWorld();
	auto& window = *world.get<window::WindowRef>().ptr;
	auto& debug_ui = world.get<platform::PlatformRef>().ptr->GetDebugUi();

	// The window's poll fills the InputSample, the world runs on it and fills the RenderFrame, the one call to the
	// Renderer draws that onto the Canvas, then the window shows it.
	window::PollWindow(world, debug_ui);
	const float dt = world.get<window::FrameClock>().dt;
	const auto& canvas = world.get<window::Canvas>();
	debug_ui.BeginFrame({static_cast<float>(canvas.width), static_cast<float>(canvas.height)}, dt);
	fixed_step::RunFrame(world, dt);
	if (auto* renderer = context_->GetRenderer()) {
		renderer->Render(world.get<render::RenderFrame>());
		world.get_mut<render::RenderStats>() = renderer->Stats();
	}
	// Closes a debug UI frame the OnDebugUI phase never finished (it didn't run); nothing is drawn.
	debug_ui.FinishFrame();
	window.Present();
}

bool App::QuitRequested() const { return context_->GetWorld()->get<window::QuitRequest>().wanted; }

void App::PostTick() const { context_->GetDeferredTaskQueue().ProcessTasks(); }

} // namespace engine
