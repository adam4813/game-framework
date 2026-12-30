#include "sdl_window.hpp"

#include <iterator>
#include <string>

#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <spdlog/spdlog.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten.h>
#include <emscripten/html5.h>
#endif

#ifdef ENGINE_DEBUG_UI
#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include "engine/debug/imgui/imgui_debug_ui.hpp"
#endif

#include "engine/debug/debug.hpp"
#include "engine/profiling/profiling.hpp"

namespace engine::window {

namespace {

constexpr double kNsPerSecond = 1e9;
// How often the Frame rate shown in FrameClock::fps is recounted.
constexpr uint64_t kFpsWindowNs = 500'000'000;

std::string AssetDirectoryPath() {
#if defined(__EMSCRIPTEN__)
	return "/assets";
#else
	const char* base = SDL_GetBasePath(); // ends with a separator; owned by SDL
	return std::string(base != nullptr ? base : "./") + "assets";
#endif
}

#if defined(__EMSCRIPTEN__)
// A browser can refuse fullscreen (an iframe without the permission); SDL would then report a fullscreen it never got.
EM_JS(int, PageAllowsFullscreen, (), { return document.fullscreenEnabled ? 1 : 0; });
#endif

#if defined(__APPLE__)
// The window's surface for WebGPU: the layer of a Metal view over the window, which must outlive the surface.
wgpu::Surface CreateWgpuSurface(const SDL_MetalView view, const wgpu::Instance& instance) {
	wgpu::SurfaceSourceMetalLayer source;
	source.layer = SDL_Metal_GetLayer(view);
	const wgpu::SurfaceDescriptor descriptor{.nextInChain = &source};
	return instance.CreateSurface(&descriptor);
}
#else
// The window's surface for WebGPU, by the platform's kind of window.
wgpu::Surface CreateWgpuSurface(SDL_Window* window, const wgpu::Instance& instance) {
	const SDL_PropertiesID props = SDL_GetWindowProperties(window);
	wgpu::SurfaceDescriptor descriptor;
#if defined(__EMSCRIPTEN__)
	wgpu::EmscriptenSurfaceSourceCanvasHTMLSelector source;
	source.selector = SDL_GetStringProperty(props, SDL_PROP_WINDOW_EMSCRIPTEN_CANVAS_ID_STRING, "#canvas");
	descriptor.nextInChain = &source;
#elif defined(_WIN32)
	wgpu::SurfaceSourceWindowsHWND source;
	source.hwnd = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
	source.hinstance = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER, nullptr);
	descriptor.nextInChain = &source;
#elif defined(__linux__)
	wgpu::SurfaceSourceWaylandSurface wayland;
	wgpu::SurfaceSourceXlibWindow xlib;
	if (std::string_view(SDL_GetCurrentVideoDriver()) == "wayland") {
		wayland.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER, nullptr);
		wayland.surface = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr);
		descriptor.nextInChain = &wayland;
	}
	else {
		xlib.display = SDL_GetPointerProperty(props, SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr);
		xlib.window = static_cast<uint64_t>(SDL_GetNumberProperty(props, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
		descriptor.nextInChain = &xlib;
	}
#else
#error "The engine has no window surface for this platform yet"
#endif
	return instance.CreateSurface(&descriptor);
}
#endif

} // namespace

SdlWindow::SdlWindow() : IWindow(AssetDirectoryPath()) {}

SdlWindow::~SdlWindow() {
	surface_ = {}; // before the window it shows
#if defined(__APPLE__)
	if (metalView_ != nullptr) {
		SDL_Metal_DestroyView(metalView_);
	}
#endif
	if (window_ != nullptr) {
		SDL_DestroyWindow(window_);
	}
	if (sdlStarted_) {
		SDL_Quit();
	}
}

void SdlWindow::Init(const int width, const int height, const std::string_view title) {
	IWindow::Init(width, height, title);
	if (!SDL_Init(SDL_INIT_VIDEO)) {
		spdlog::critical("SDL_Init: {}", SDL_GetError());
		return;
	}
	sdlStarted_ = true;
	window_ = SDL_CreateWindow(
		std::string(title).c_str(),
		width,
		height,
		SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY
	);
	if (window_ == nullptr) {
		spdlog::critical("SDL_CreateWindow: {}", SDL_GetError());
		return;
	}
	// Typed text: SDL sends none until asked. Poll asks again whenever imgui's binding stopped it.
	SDL_StartTextInput(window_);
	startNs_ = SDL_GetTicksNS();
	frameStartNs_ = startNs_;
	fpsStartNs_ = startNs_;
	SetFrameRate({});
}

void SdlWindow::AttachGpu(const gfx::Gpu& gpu) {
#if defined(__APPLE__)
	// Made once: a new GPU after a device loss gets a new surface on the same view.
	if (metalView_ == nullptr) {
		metalView_ = SDL_Metal_CreateView(window_);
	}
	if (metalView_ == nullptr) {
		spdlog::critical("SDL_Metal_CreateView: {}", SDL_GetError());
		return;
	}
	surface_ = gfx::Surface(CreateWgpuSurface(metalView_, gpu.instance), gpu);
#else
	surface_ = gfx::Surface(CreateWgpuSurface(window_, gpu.instance), gpu);
#endif
	SizeSurface();
}

bool SdlWindow::Ask(
	const std::string_view message,
	const std::string_view accept,
	const std::string_view decline
) const {
	constexpr int kAccept = 1;
	constexpr int kDecline = 0;
	const std::string text{message};
	const std::string accept_text{accept};
	const std::string decline_text{decline};
	const SDL_MessageBoxButtonData buttons[] = {
		{.flags = 0, .buttonID = kAccept, .text = accept_text.c_str()},
		{.flags = SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT,
		 .buttonID = kDecline,
		 .text = decline_text.c_str()},
	};
	const SDL_MessageBoxData box{
		.flags = SDL_MESSAGEBOX_WARNING,
		.window = window_,
		.title = SDL_GetWindowTitle(window_),
		.message = text.c_str(),
		.numbuttons = static_cast<int>(std::size(buttons)),
		.buttons = buttons,
		.colorScheme = nullptr,
	};
	int pressed = kDecline;
	if (!SDL_ShowMessageBox(&box, &pressed)) {
		spdlog::error("SDL could not show the message box: {}", SDL_GetError());
		return false;
	}
	return pressed == kAccept;
}

void SdlWindow::ShowError(const std::string_view message) const {
	const std::string text{message};
	if (!SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, SDL_GetWindowTitle(window_), text.c_str(), window_)) {
		spdlog::error("SDL could not show the message box: {}", SDL_GetError());
	}
}

void SdlWindow::SizeSurface() {
	int width = 0;
	int height = 0;
	SDL_GetWindowSizeInPixels(window_, &width, &height);
	surface_.Configure(
		static_cast<uint32_t>(width),
		static_cast<uint32_t>(height),
		frameRate_.mode == FrameRateMode::VSync
	);
}

void SdlWindow::SetFullscreen(const bool fullscreen) {
#if defined(__EMSCRIPTEN__)
	// Straight to the browser: the canvas's CSS size follows the screen, and SDL follows the
	// canvas. A request made outside a click or key waits for the next one.
	if (!fullscreen) {
		emscripten_exit_fullscreen();
	}
	else if (PageAllowsFullscreen() != 0) {
		emscripten_request_fullscreen("#canvas", EM_TRUE);
	}
	else {
		spdlog::warn("This page isn't allowed to go fullscreen");
	}
#else
	// No display mode set, so SDL's fullscreen is a borderless window over the whole monitor.
	if (!SDL_SetWindowFullscreen(window_, fullscreen)) {
		spdlog::warn("SDL_SetWindowFullscreen: {}", SDL_GetError());
	}
#endif
}

void SdlWindow::SetFrameRate(const FrameRate& rate) {
	frameRate_ = rate;
	// VSync waits for the display; Capped and Uncapped show each Frame at once, Capped after WaitForFrameCap.
	SizeSurface();
}

void SdlWindow::WaitForFrameCap() const {
#if !defined(__EMSCRIPTEN__)
	if (frameRate_.mode != FrameRateMode::Capped || frameRate_.cap <= 0) {
		return;
	}
	const auto period = static_cast<uint64_t>(kNsPerSecond / frameRate_.cap);
	const uint64_t now = SDL_GetTicksNS();
	if (now < frameStartNs_ + period) {
		SDL_DelayPrecise(frameStartNs_ + period - now);
	}
#endif
}

bool SdlWindow::CursorLocked() const {
#if defined(__EMSCRIPTEN__)
	// SDL reports the lock it asked for, not the one the browser holds.
	EmscriptenPointerlockChangeEvent status{};
	return emscripten_get_pointerlock_status(&status) == EMSCRIPTEN_RESULT_SUCCESS && status.isActive;
#else
	return SDL_GetWindowRelativeMouseMode(window_);
#endif
}

void SdlWindow::ApplyCursorLock(const bool wanted, const bool press_on_debug_ui) {
	const bool held = CursorLocked();
#if defined(__EMSCRIPTEN__)
	if (!held && SDL_GetWindowRelativeMouseMode(window_)) {
		SDL_SetWindowRelativeMouseMode(window_, false); // the browser dropped the lock; the request stands
	}
#endif
	const bool ask_again = wanted && !held && mousePressed_ && !press_on_debug_ui;
	if (wanted == cursorLockAsked_ && !ask_again) {
		return;
	}
	cursorLockAsked_ = wanted;
	if (!SDL_SetWindowRelativeMouseMode(window_, wanted)) {
		spdlog::warn("SDL_SetWindowRelativeMouseMode: {}", SDL_GetError());
	}
}

void SdlWindow::Handle(const SDL_Event& event, [[maybe_unused]] const bool to_debug_ui) {
#ifdef ENGINE_DEBUG_UI
	if (to_debug_ui) {
		// SDL names no window for a button released off this one (off the canvas in a browser), and imgui's binding drops
		// an event of a window it doesn't know, so a dragged panel would follow the mouse until the next click.
		SDL_Event for_debug_ui = event;
		if (event.type == SDL_EVENT_MOUSE_BUTTON_UP && event.button.windowID == 0) {
			for_debug_ui.button.windowID = SDL_GetWindowID(window_);
		}
		ImGui_ImplSDL3_ProcessEvent(&for_debug_ui);
	}
#endif
	if (event.type == SDL_EVENT_QUIT) {
		closeRequested_ = true;
	}
	if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
		&& (event.button.button == SDL_BUTTON_LEFT || event.button.button == SDL_BUTTON_RIGHT)) {
		mousePressed_ = true;
	}
	input_.Handle(event);
}

void SdlWindow::UpdateClock() {
	const uint64_t now = SDL_GetTicksNS();
	clock_.dt = static_cast<float>(static_cast<double>(now - frameStartNs_) / kNsPerSecond);
	clock_.time = static_cast<double>(now - startNs_) / kNsPerSecond;
	frameStartNs_ = now;
	++fpsFrames_;
	if (now - fpsStartNs_ >= kFpsWindowNs) {
		clock_.fps = static_cast<int>(fpsFrames_ * kNsPerSecond / static_cast<double>(now - fpsStartNs_) + 0.5);
		fpsFrames_ = 0;
		fpsStartNs_ = now;
	}
}

WindowPoll SdlWindow::Poll(const input::CursorLock& cursor_lock, debug::IDebugUiBackend& debug_ui) {
	profiling::Zone _zone{"Window::Poll"};
	WaitForFrameCap();
	UpdateClock();

	// imgui's binding sees events only while the debug UI shows: hidden, its queue would grow.
	bool to_debug_ui = false;
#ifdef ENGINE_DEBUG_UI
	to_debug_ui = debug_ui.IsVisible() && ImGui::GetCurrentContext() != nullptr;
	if (to_debug_ui && ImGui::GetIO().BackendPlatformUserData == nullptr) {
		ImGui_ImplSDL3_InitForOther(window_);
		debug::OnImGuiShutdown([] {
			if (ImGui::GetIO().BackendPlatformUserData != nullptr) {
				ImGui_ImplSDL3_Shutdown();
			}
		});
	}
#endif

#if defined(__EMSCRIPTEN__)
	// SDL re-reads the page's pixel ratio only on a resize, and a ratio change alone (a move to another monitor) raises
	// none, so SDL would go on drawing at the old resolution. Raise one; SDL's handler resizes the canvas right away.
	if (const double ratio = emscripten_get_device_pixel_ratio(); ratio != pixelRatio_) {
		pixelRatio_ = ratio;
		EM_ASM(window.dispatchEvent(new Event("resize")));
	}
#endif
	input_.BeginFrame();
	closeRequested_ = false;
	mousePressed_ = false;
	SDL_Event event;
	while (SDL_PollEvent(&event)) {
		Handle(event, to_debug_ui);
	}
#if !defined(__EMSCRIPTEN__)
	// A minimized window runs no Frames: wait for it to come back, or for a close.
	while ((SDL_GetWindowFlags(window_) & SDL_WINDOW_MINIMIZED) != 0 && !closeRequested_ && SDL_WaitEvent(&event)) {
		Handle(event, to_debug_ui);
	}
#endif
	if (!SDL_TextInputActive(window_)) {
		SDL_StartTextInput(window_); // imgui's binding stops it when its own text field lets go
	}
	SizeSurface();
	ApplyCursorLock(cursor_lock.wanted, debug_ui.CapturesMouse());

	int pixel_width = 0;
	int pixel_height = 0;
	SDL_GetWindowSizeInPixels(window_, &pixel_width, &pixel_height);
	// The same fit the Renderer draws the Canvas through, in the surface's pixels. SDL moves the mouse in window
	// coordinates, which on a high-density display are larger than pixels.
	input::InputSample sample =
		input_.Sample(FitCanvas(CanvasSize(), pixel_width, pixel_height), SDL_GetWindowPixelDensity(window_));
	sample.cursor_locked = CursorLocked();

#ifdef ENGINE_DEBUG_UI
	// The toggle key is the engine's, never the game's; it is ignored while typing into an ImGui field, and the toggle
	// Frame's typed characters are dropped so it never lands in a text field.
	const auto toggle = static_cast<std::size_t>(input::kDebugUiToggleKey);
	if (sample.key_presses[toggle] && !debug_ui.CapturesKeyboard()) {
		debug_ui.SetVisible(!debug_ui.IsVisible());
		sample.text.clear();
	}
	sample.key_presses[toggle] = false;
	sample.keys_down[toggle] = false;
	if (debug_ui.IsVisible() && ImGui::GetIO().BackendPlatformUserData != nullptr) {
		ImGui_ImplSDL3_NewFrame();
	}
#endif

	return {
		.state =
			{.width = pixel_width,
			 .height = pixel_height,
			 .focused = (SDL_GetWindowFlags(window_) & SDL_WINDOW_INPUT_FOCUS) != 0},
		.clock = clock_,
		.input = std::move(sample),
#if defined(__EMSCRIPTEN__)
		.close_requested = false, // a page has no close button of its own
#else
		.close_requested = closeRequested_,
#endif
	};
}

void SdlWindow::Present() {
	profiling::Zone _zone{"Window::Present"}; // includes the wait for the display
	surface_.Present();
}

glm::vec2 SdlWindow::DebugUiSize() const {
	int width = 0;
	int height = 0;
	SDL_GetWindowSize(window_, &width, &height);
	return {static_cast<float>(width), static_cast<float>(height)};
}

} // namespace engine::window
