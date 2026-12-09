#include "app.hpp"

#include "engine/core/core.hpp"
#include "engine/engine_context.hpp"
#include "engine/fixed_step/fixed_step.hpp"
#include "engine/platform/platform.hpp"
#include "engine/render/render.hpp"

namespace engine {

App::App(EngineContext* context) : context_(context) {}

App::~App() = default;

void App::Tick() const {
	auto* world = context_->GetWorld();
	auto* platform = world->get<platform::PlatformRef>().ptr;

	const float dt = platform->DeltaTime();

	// The world fills the RenderFrame, the one call to the Renderer draws it onto the Canvas, then the window shows it.
	platform->BeginFrame();
	fixed_step::RunFrame(*world, dt);
	if (auto* renderer = context_->GetRenderer()) {
		renderer->Render(world->get<render::RenderFrame>());
		world->get_mut<render::RenderStats>() = renderer->Stats();
	}
	platform->EndFrame();
}

void App::PostTick() const { context_->GetDeferredTaskQueue().ProcessTasks(); }

} // namespace engine
