// Link check for the engine's WASM build: CI's engine workflow builds this instead of every Game Target.
// It is never run. It boots the engine the way a game's main.cpp does, with no scenes, so the link
// exercises the real entry points; the whole engine_lib archive is linked too (see CMakeLists.txt).

#include <emscripten.h>

#include <memory>

#include "engine/app/app.hpp"
#include "engine/audio/miniaudio/miniaudio_audio.hpp"
#include "engine/engine.hpp"
#include "engine/window/raylib/raylib_window.hpp"

#ifdef ENGINE_RENDERER_WEBGPU
#include <webgpu/webgpu.h>
#endif

namespace {

engine::App* g_app = nullptr;

void TickWrapper() {
	g_app->Tick();
	g_app->PostTick();
}

} // namespace

int main() {
#ifdef ENGINE_RENDERER_WEBGPU
	// Nothing in the engine calls WebGPU yet, so this call is what links emdawnwebgpu and its JS library.
	wgpuInstanceRelease(wgpuCreateInstance(nullptr));
#endif

	auto window = std::make_unique<engine::window::RaylibWindow>();
	window->Init(640, 360, "engine_wasm_link");

	const auto context = std::make_unique<engine::EngineContext>(std::move(window));
	engine::audio::SetBackend(*context->GetWorld(), std::make_unique<engine::audio::MiniaudioAudio>());
	engine::App app(context.get());

	g_app = &app;
	emscripten_set_main_loop(TickWrapper, 0, 1);
	return 0;
}
