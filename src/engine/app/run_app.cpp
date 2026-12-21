#include "run_app.hpp"

#include <expected>
#include <memory>
#include <string>
#include <string_view>

#include <spdlog/sinks/basic_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/spdlog.h>

#include "engine/app/app.hpp"
#include "engine/audio/audio.hpp"
#include "engine/audio/miniaudio/miniaudio_audio.hpp"
#include "engine/core/core.hpp"
#include "engine/debug/debug.hpp"
#include "engine/debug/imgui/imgui_debug_ui.hpp"
#include "engine/ecs/flecs_remote.hpp"
#include "engine/engine_context.hpp"
#include "engine/profiling/profiling_trace.hpp"
#include "engine/save/save.hpp"

#ifdef ENGINE_RENDERER_WEBGPU
#include "engine/gfx/gfx.hpp"
#include "engine/render/webgpu/recovering_renderer.hpp"
#include "engine/render/webgpu/webgpu_renderer.hpp"
#include "engine/window/sdl/sdl_window.hpp"
#else
#include "engine/render/raylib/raylib_renderer.hpp"
#include "engine/window/raylib/raylib_window.hpp"
#endif

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>

#include "engine/save/local_storage/local_storage_save_store.hpp"
#else
#include "engine/save/file/file_save_store.hpp"
#endif

namespace engine {

namespace {

#if defined(__EMSCRIPTEN__)
App* g_app = nullptr;

void TickWrapper() {
	g_app->Tick();
	g_app->PostTick();
}
#endif

void FlecsLogHandler(const int32_t level, const char* file, const int32_t line, const char* msg) {
	switch (level) {
	case 0: spdlog::trace("[Flecs] {}:{}: {}", file, line, msg); break;
	case -2: spdlog::warn("[Flecs] {}:{}: {}", file, line, msg); break;
	case -3: spdlog::error("[Flecs] {}:{}: {}", file, line, msg); break;
	case -4: spdlog::critical("[Flecs] {}:{}: {}", file, line, msg); break;
	default: spdlog::info("[Flecs] {}:{}: {}", file, line, msg); break;
	}
}

// Tee logs to both console (color) and a persistent file so crashes are captured.
void InstallLogging(const std::string& log_file) {
	const auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
	const auto file_sink = std::make_shared<spdlog::sinks::basic_file_sink_mt>(log_file, true /*truncate*/);
	const auto logger = std::make_shared<spdlog::logger>("default", spdlog::sinks_init_list{console_sink, file_sink});
	logger->set_level(spdlog::level::trace);
	spdlog::set_default_logger(logger);

	ecs_os_set_api_defaults();
	ecs_os_api_t os_api = ecs_os_get_api();
	os_api.log_ = FlecsLogHandler;
	ecs_os_set_api(&os_api);
	profiling::InstallFlecsSystemZones();
}

#ifdef ENGINE_RENDERER_WEBGPU
// A run nobody watches, which must never wait on a message box: CI sets CI.
bool Unattended() { return core::ReadEnv("CI").has_value(); }

// How the desktop picks its adapter. ENGINE_NO_HARDWARE_GPU leaves GPUs out, as on a PC without one, to try the
// software path. Before a software adapter the player is asked every launch, unless the run is unattended, which runs on
// it. The web ignores the options: the page picked the adapter.
gfx::GpuStartOptions GpuOptions(const window::SdlWindow& window) {
	gfx::GpuStartOptions options{.hardware = !core::ReadEnv("ENGINE_NO_HARDWARE_GPU").has_value()};
	if (!Unattended()) {
		options.run_on_software = [&window](const std::string_view reason) {
			return window.Ask(gfx::NoHardwareAdapterMessage(reason), gfx::kRunAnywayButton, gfx::kQuitButton);
		};
	}
	return options;
}

#if defined(__EMSCRIPTEN__)
// Shows `message` in place of the game, for good (tools/wasm_shell.html's status line): the canvas goes, since its frozen
// image would show through the message.
EM_JS(void, ShowPageMessage, (const char* message), {
	Module["canvas"].style.visibility = "hidden";
	Module["setStatus"](UTF8ToString(message));
	Module["setStatus"] = function(){};
});
#endif

// The WebGPU Renderer on `gpu`, made again on a new device when the device is lost. The new device is on the same kind
// of adapter: software only when the game already ran on it. When recovery gives up, the web shows the shell's message
// and stops the main loop; the desktop shows an error box (unless unattended), and RunApp leaves its loop and exits
// non-zero (HasFailed). Nothing is saved either way.
std::unique_ptr<render::RecoveringRenderer>
MakeRenderer(gfx::Gpu gpu, window::SdlWindow& window, const std::string& asset_dir, gfx::GpuStartOptions options) {
	// Nobody is asked again: a software adapter only when the game already ran on one.
	options.run_on_software = [software = gpu.software](std::string_view) { return software; };
	auto first = std::make_unique<render::WebGpuRenderer>(std::move(gpu), window.Surface(), asset_dir);
	auto restart =
		[&window, asset_dir, options]() -> std::expected<std::unique_ptr<render::WebGpuRenderer>, std::string> {
		auto restarted = gfx::RestartGpu(options);
		if (!restarted) {
			return std::unexpected(std::move(restarted.error().reason));
		}
		if (!*restarted) {
			return nullptr;
		}
		window.AttachGpu(**restarted);
		return std::make_unique<render::WebGpuRenderer>(**std::move(restarted), window.Surface(), asset_dir);
	};
	auto failed = [&window](const std::string_view reason) {
#if defined(__EMSCRIPTEN__)
		static_cast<void>(window);
		static_cast<void>(reason);
		ShowPageMessage(std::string(gfx::kWebRecoveryFailedMessage).c_str());
		emscripten_pause_main_loop();
#else
		if (!Unattended()) {
			window.ShowError(gfx::RecoveryFailedMessage(reason));
		}
#endif
	};
	return std::make_unique<render::RecoveringRenderer>(std::move(first), std::move(restart), std::move(failed));
}
#endif

} // namespace

int RunApp(const AppConfig& config, const std::function<void(flecs::world&)>& setup) {
	InstallLogging(config.log_file);

	// Static so the WASM main loop, which never returns here, still sees live objects.
	static std::unique_ptr<EngineContext> context;
#ifdef ENGINE_RENDERER_WEBGPU
	// The window first: on the web, SDL resets the canvas it opens on, so the surface comes after it.
	auto window = std::make_unique<window::SdlWindow>();
	window->Init(config.window_width, config.window_height, config.window_title);
	if (!window->IsOpen()) {
		return 1;
	}
	const gfx::GpuStartOptions gpu_options = GpuOptions(*window);
	auto gpu = gfx::StartGpu(gpu_options);
	if (!gpu) {
		spdlog::critical("The game can't start its graphics: {}", gpu.error().reason);
#if !defined(__EMSCRIPTEN__)
		// A player who quit at the software prompt has already been told; anyone else hears why.
		if (gpu.error().kind != gfx::GpuStartError::Kind::Declined && !Unattended()) {
			window->ShowError(gfx::NoAdapterMessage(gpu.error().reason));
		}
#endif
		return 1;
	}
	window->AttachGpu(*gpu);
	auto renderer = MakeRenderer(*std::move(gpu), *window, window->AssetDirectory(), gpu_options);
#if !defined(__EMSCRIPTEN__)
	// Kept to leave the loop when graphics stop for good; the context owns it, and outlives the loop.
	const render::RecoveringRenderer* recovering = renderer.get();
#endif
	context = std::make_unique<EngineContext>(std::move(window));
	context->SetRenderer(std::move(renderer)); // before setup: physics asks whether one exists
#else
	auto window = std::make_unique<window::RaylibWindow>();
	window->Init(config.window_width, config.window_height, config.window_title);
	context = std::make_unique<EngineContext>(std::move(window));
	context->SetRenderer(std::make_unique<render::RaylibRenderer>()); // before setup: physics asks whether one exists
#endif
	auto& world = *context->GetWorld();
	audio::SetBackend(world, std::make_unique<audio::MiniaudioAudio>()); // before setup loads a sound
#ifdef ENGINE_DEBUG_UI
	debug::SetBackend(world, std::make_unique<debug::ImGuiDebugUi>());
#endif

	// Before the game's setup imports the save module, so the module keeps this backend.
#if defined(__EMSCRIPTEN__)
	save::SetBackend(world, std::make_unique<save::LocalStorageSaveStore>());
#else
	save::SetBackend(world, std::make_unique<save::FileSaveStore>(save::DefaultSaveDirectory()));
#endif

#if !defined(__EMSCRIPTEN__)
	// REST API requires TCP sockets, which browsers don't offer.
	if (config.rest_port) {
		ecs::InitializeRemoteAPI(world, *config.rest_port);
	}
	else {
		ecs::InitializeRemoteAPI(world);
	}
	if (config.worker_threads > 0) {
		world.set_threads(config.worker_threads);
	}
#endif

	static std::unique_ptr<App> app;
	app = std::make_unique<App>(context.get());

	// The game layer reads the EngineContext from the world singleton set by the context constructor.
	setup(world);

#if defined(__EMSCRIPTEN__)
	g_app = app.get();
	emscripten_set_main_loop(TickWrapper, 0, 1);
#else
#ifdef ENGINE_RENDERER_WEBGPU
	const auto graphics_failed = [recovering] { return recovering->HasFailed(); };
#else
	const auto graphics_failed = [] { return false; };
#endif
	while (!app->QuitRequested() && !graphics_failed()) {
		app->Tick();
		app->PostTick();
		profiling::MarkFrame();
	}
	const bool failed = graphics_failed();
	// Here, not at static teardown: the context closes the world, the Renderer and the Window in that order.
	app.reset();
	context.reset();
	if (failed) {
		return 1;
	}
#endif

	return 0;
}

} // namespace engine
