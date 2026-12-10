#include "raylib_backend.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <raylib.h>
#include <rlgl.h>
#include <spdlog/spdlog.h>

#include "engine/audio/synth_source.hpp"
#include "engine/core/core.hpp"
#include "engine/input/input.hpp"
#include "engine/platform/imgui/imgui_debug_ui.hpp"
#include "engine/platform/raylib/raylib_canvas.hpp"
#include "engine/platform/raylib/rl_imgui.hpp"
#include "engine/profiling/profiling.hpp"

using engine::core::Rect;
using engine::core::Rgba;

namespace engine::platform {

namespace {

// Single-instance sound storage (one RaylibBackend per process). Keeps the
// raylib Sound type out of the header.
std::vector<Sound> g_sounds;
// Maps canonical path → sound handle; prevents re-loading the same file from disk.
std::unordered_map<std::string, int> g_sound_paths;
// Streamed music, stored the same way as sounds.
std::vector<Music> g_music;
std::unordered_map<std::string, int> g_music_paths;

// The procedural audio stream and the source it pulls from. raylib's AudioCallback carries no user
// pointer, so the static trampoline reaches the active source through this global.
constexpr unsigned int kSynthSampleBits = 32; // f32 samples
constexpr unsigned int kSynthChannels = 1;    // mono; raylib's mixer spreads it to the device's channels
AudioStream g_synth_stream{};
std::atomic<audio::SynthSource*> g_synth_source{nullptr};

// Runs on the audio thread under raylib's audio lock (on web: the main thread, between frames).
// Must not lock, allocate, log, or call raylib — see audio::SynthSource.
void SynthTrampoline(void* buffer, const unsigned int frames) {
	static constexpr profiling::ZoneSite
		kSite{.name = "Platform::SynthCallback", .function = __func__, .file = __FILE__, .line = __LINE__};
	profiling::StaticZone _zone{kSite};
	const std::span out{static_cast<float*>(buffer), frames};
	audio::SynthSource* source = g_synth_source.load(std::memory_order_acquire);
	if (source == nullptr) {
		std::ranges::fill(out, 0.0F);
		return;
	}
	source->Render(out);
}

// The last CursorLock request passed on to raylib.
bool g_cursor_lock_asked = false;

// The logical canvas everything is drawn into, sized at Init. The RaylibRenderer draws into it (RaylibCanvas) and
// EndFrame scales it to fit the window, so the game keeps its fixed-pixel layout at any window size.
RenderTexture2D g_canvas{};

// Where the canvas lands in the window: as large as fits at its own aspect ratio, centred.
Rectangle CanvasDest() {
	const auto canvas_w = static_cast<float>(g_canvas.texture.width);
	const auto canvas_h = static_cast<float>(g_canvas.texture.height);
	const auto window_w = static_cast<float>(GetScreenWidth());
	const auto window_h = static_cast<float>(GetScreenHeight());
	const float scale = std::min(window_w / canvas_w, window_h / canvas_h);
	const float w = canvas_w * scale;
	const float h = canvas_h * scale;
	return {.x = (window_w - w) / 2.0F, .y = (window_h - h) / 2.0F, .width = w, .height = h};
}

// Canvas pixels per window pixel. 1 while the window is minimized and has no size.
float CanvasPerWindowPixel() {
	const float w = CanvasDest().width;
	return w > 0.0F ? static_cast<float>(g_canvas.texture.width) / w : 1.0F;
}

// Window pixels per unit of raylib's raw mouse position. 1 on desktop. On the web, GLFW keeps scaling the mouse to
// the window size it was created with (the canvas size), so once the page resizes the window the raw position
// shrinks by canvas / window. Undo that, or clicks and hover land off target everywhere except at the canvas size.
Vector2 RawMousePerWindowPixel() {
#if defined(__EMSCRIPTEN__)
	const auto canvas_w = static_cast<float>(g_canvas.texture.width);
	const auto canvas_h = static_cast<float>(g_canvas.texture.height);
	const auto window_w = static_cast<float>(GetScreenWidth());
	const auto window_h = static_cast<float>(GetScreenHeight());
	if (canvas_w > 0.0F && canvas_h > 0.0F && window_w > 0.0F && window_h > 0.0F) {
		return {window_w / canvas_w, window_h / canvas_h};
	}
#endif
	return {1.0F, 1.0F};
}

// The debug UI: the ImGui overlay when compiled in (created in Init), else the no-op base.
DebugUi g_null_debug_ui;
#ifdef ENGINE_DEBUG_UI
std::unique_ptr<ImGuiDebugUi> g_debug_ui;
#endif

// Keys the engine owns and the game never sees: the debug UI toggle, when the debug UI is built.
bool IsReservedKey([[maybe_unused]] const int key_code) {
#ifdef ENGINE_DEBUG_UI
	return key_code == input::kDebugUiToggleKey;
#else
	return false;
#endif
}

int KeyCodeToRay(const int key_code) {
	switch (key_code) {
	// Special keys
	case input::KeyCode::Space: return KEY_SPACE;
	case input::KeyCode::Apostrophe: return KEY_APOSTROPHE;
	case input::KeyCode::Comma: return KEY_COMMA;
	case input::KeyCode::Minus: return KEY_MINUS;
	case input::KeyCode::Period: return KEY_PERIOD;
	case input::KeyCode::Slash: return KEY_SLASH;

	// Numbers
	case input::KeyCode::Key0: return KEY_ZERO;
	case input::KeyCode::Key1: return KEY_ONE;
	case input::KeyCode::Key2: return KEY_TWO;
	case input::KeyCode::Key3: return KEY_THREE;
	case input::KeyCode::Key4: return KEY_FOUR;
	case input::KeyCode::Key5: return KEY_FIVE;
	case input::KeyCode::Key6: return KEY_SIX;
	case input::KeyCode::Key7: return KEY_SEVEN;
	case input::KeyCode::Key8: return KEY_EIGHT;
	case input::KeyCode::Key9: return KEY_NINE;

	// Symbols
	case input::KeyCode::Semicolon: return KEY_SEMICOLON;
	case input::KeyCode::Equals: return KEY_EQUAL;
	case input::KeyCode::LeftBracket: return KEY_LEFT_BRACKET;
	case input::KeyCode::Backslash: return KEY_BACKSLASH;
	case input::KeyCode::RightBracket: return KEY_RIGHT_BRACKET;
	case input::KeyCode::Grave: return KEY_GRAVE;

	// Letters
	case input::KeyCode::A: return KEY_A;
	case input::KeyCode::B: return KEY_B;
	case input::KeyCode::C: return KEY_C;
	case input::KeyCode::D: return KEY_D;
	case input::KeyCode::E: return KEY_E;
	case input::KeyCode::F: return KEY_F;
	case input::KeyCode::G: return KEY_G;
	case input::KeyCode::H: return KEY_H;
	case input::KeyCode::I: return KEY_I;
	case input::KeyCode::J: return KEY_J;
	case input::KeyCode::K: return KEY_K;
	case input::KeyCode::L: return KEY_L;
	case input::KeyCode::M: return KEY_M;
	case input::KeyCode::N: return KEY_N;
	case input::KeyCode::O: return KEY_O;
	case input::KeyCode::P: return KEY_P;
	case input::KeyCode::Q: return KEY_Q;
	case input::KeyCode::R: return KEY_R;
	case input::KeyCode::S: return KEY_S;
	case input::KeyCode::T: return KEY_T;
	case input::KeyCode::U: return KEY_U;
	case input::KeyCode::V: return KEY_V;
	case input::KeyCode::W: return KEY_W;
	case input::KeyCode::X: return KEY_X;
	case input::KeyCode::Y: return KEY_Y;
	case input::KeyCode::Z: return KEY_Z;

	// Navigation/Special keys
	case input::KeyCode::Escape: return KEY_ESCAPE;
	case input::KeyCode::Return: return KEY_ENTER;
	case input::KeyCode::Tab: return KEY_TAB;
	case input::KeyCode::Backspace: return KEY_BACKSPACE;
	case input::KeyCode::Insert: return KEY_INSERT;
	case input::KeyCode::Delete: return KEY_DELETE;

	// Arrow keys
	case input::KeyCode::Right: return KEY_RIGHT;
	case input::KeyCode::Left: return KEY_LEFT;
	case input::KeyCode::Down: return KEY_DOWN;
	case input::KeyCode::Up: return KEY_UP;

	// Navigation keys
	case input::KeyCode::PageUp: return KEY_PAGE_UP;
	case input::KeyCode::PageDown: return KEY_PAGE_DOWN;
	case input::KeyCode::Home: return KEY_HOME;
	case input::KeyCode::End: return KEY_END;

	// Lock keys
	case input::KeyCode::CapsLock: return KEY_CAPS_LOCK;
	case input::KeyCode::ScrollLock: return KEY_SCROLL_LOCK;
	case input::KeyCode::NumLock: return KEY_NUM_LOCK;
	case input::KeyCode::PrintScreen: return KEY_PRINT_SCREEN;
	case input::KeyCode::Pause: return KEY_PAUSE;

	// Function keys
	case input::KeyCode::F1: return KEY_F1;
	case input::KeyCode::F2: return KEY_F2;
	case input::KeyCode::F3: return KEY_F3;
	case input::KeyCode::F4: return KEY_F4;
	case input::KeyCode::F5: return KEY_F5;
	case input::KeyCode::F6: return KEY_F6;
	case input::KeyCode::F7: return KEY_F7;
	case input::KeyCode::F8: return KEY_F8;
	case input::KeyCode::F9: return KEY_F9;
	case input::KeyCode::F10: return KEY_F10;
	case input::KeyCode::F11: return KEY_F11;
	case input::KeyCode::F12: return KEY_F12;

	// Modifier keys
	case input::KeyCode::LeftShift: return KEY_LEFT_SHIFT;
	case input::KeyCode::LeftCtrl: return KEY_LEFT_CONTROL;
	case input::KeyCode::LeftAlt: return KEY_LEFT_ALT;
	case input::KeyCode::LeftCmd: return KEY_LEFT_SUPER;
	case input::KeyCode::RightShift: return KEY_RIGHT_SHIFT;
	case input::KeyCode::RightCtrl: return KEY_RIGHT_CONTROL;
	case input::KeyCode::RightAlt: return KEY_RIGHT_ALT;
	case input::KeyCode::RightCmd: return KEY_RIGHT_SUPER;

	// Numpad keys
	case input::KeyCode::NumPad0: return KEY_KP_0;
	case input::KeyCode::NumPad1: return KEY_KP_1;
	case input::KeyCode::NumPad2: return KEY_KP_2;
	case input::KeyCode::NumPad3: return KEY_KP_3;
	case input::KeyCode::NumPad4: return KEY_KP_4;
	case input::KeyCode::NumPad5: return KEY_KP_5;
	case input::KeyCode::NumPad6: return KEY_KP_6;
	case input::KeyCode::NumPad7: return KEY_KP_7;
	case input::KeyCode::NumPad8: return KEY_KP_8;
	case input::KeyCode::NumPad9: return KEY_KP_9;
	case input::KeyCode::NumPadDecimal: return KEY_KP_DECIMAL;
	case input::KeyCode::NumPadDivide: return KEY_KP_DIVIDE;
	case input::KeyCode::NumPadMultiply: return KEY_KP_MULTIPLY;
	case input::KeyCode::NumPadSubtract: return KEY_KP_SUBTRACT;
	case input::KeyCode::NumPadAdd: return KEY_KP_ADD;
	case input::KeyCode::NumPadEnter: return KEY_KP_ENTER;

	default: return 0;
	}
}

// Passes the game's lock request on to raylib when it changes. A browser can refuse the lock or drop it later (Esc), so
// a lock that is wanted but not held is asked for again on a mouse press, the gesture the browser needs, unless the
// press is on a debug panel. On desktop the lock holds once asked for. Leaves raylib's mouse offset and scale at none.
void ApplyCursorLock(const bool wanted, const bool press_on_debug_ui) {
	const bool held = IsCursorHidden();
	const bool pressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT) || IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
	const bool ask_again = wanted && !held && pressed && !press_on_debug_ui;
	if (wanted == g_cursor_lock_asked && !ask_again) {
		return;
	}
	g_cursor_lock_asked = wanted;

	// With no offset or scale, raylib reports the position in the units SetMousePosition takes.
	SetMouseOffset(0, 0);
	SetMouseScale(1.0F, 1.0F);
	const Vector2 position = GetMousePosition();
	if (wanted) {
		DisableCursor();
	}
	else {
		EnableCursor();
	}
	// raylib moved the mouse to the window's center. Put it back when the lock wasn't held, or this press and every one
	// until the mouse next moves would land there, whether or not the browser grants the lock.
	if (!held) {
		SetMousePosition(static_cast<int>(position.x), static_cast<int>(position.y));
	}
}

// The printable characters of `chars`, plus newline and tab.
std::string PrintableText(const std::vector<int>& chars) {
	std::string text;
	for (const int ch : chars) {
		if ((ch >= 32 && ch <= 126) || ch == '\n' || ch == '\t') {
			text += static_cast<char>(ch);
		}
	}
	return text;
}

// This Frame's input as raylib reports it. `chars` is the typed characters, already drained from raylib's queue.
input::InputSample SampleInput(const std::vector<int>& chars) {
	input::InputSample sample;
	for (const auto& [name, code] : input::KeyNames()) {
		if (IsReservedKey(code)) {
			continue;
		}
		const int key = KeyCodeToRay(code);
		const auto index = static_cast<std::size_t>(code);
		sample.keys_down[index] = IsKeyDown(key);
		sample.key_presses[index] = IsKeyPressed(key) || IsKeyPressedRepeat(key);
	}
	sample.left_down = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
	sample.right_down = IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
	sample.middle_down = IsMouseButtonDown(MOUSE_BUTTON_MIDDLE);

	const Vector2 position = GetMousePosition();
	sample.position = {.x = position.x, .y = position.y};
	// raylib's mouse scale doesn't reach the delta. Undoing the web's GLFW mouse scaling gives window pixels, the same
	// at any window size; the Canvas scale on top of that gives Canvas pixels.
	const Vector2 delta = GetMouseDelta();
	const Vector2 raw = RawMousePerWindowPixel();
	const float to_canvas = CanvasPerWindowPixel();
	sample.raw_delta = {.x = delta.x * raw.x, .y = delta.y * raw.y};
	sample.delta = {.x = sample.raw_delta.x * to_canvas, .y = sample.raw_delta.y * to_canvas};
	const Vector2 wheel = GetMouseWheelMoveV();
	sample.wheel = {.x = wheel.x, .y = wheel.y};

	sample.text = PrintableText(chars);
	sample.cursor_locked = IsCursorHidden(); // asks raylib: the browser drops the pointer lock on Esc
	return sample;
}
} // namespace

const RenderTexture2D& RaylibCanvas() { return g_canvas; }

void RaylibBackend::Init(const int width, const int height, const std::string_view title) {
	SetConfigFlags(FLAG_WINDOW_RESIZABLE);
	InitWindow(width, height, std::string(title).c_str());
	g_canvas = LoadRenderTexture(width, height);
	::SetTextureFilter(g_canvas.texture, TEXTURE_FILTER_BILINEAR);
	SetExitKey(KEY_NULL); // we use Esc for pause, not window-close
	SetFrameRate({});
	InitAudioDevice();
#ifdef ENGINE_DEBUG_UI
	g_debug_ui = std::make_unique<ImGuiDebugUi>();
	rlimgui::Setup();
#endif
}

bool RaylibBackend::ShouldClose() const { return WindowShouldClose(); }

void RaylibBackend::Shutdown() {
#ifdef ENGINE_DEBUG_UI
	rlimgui::Shutdown();
	g_debug_ui.reset();
#endif
	for (const Sound& s : g_sounds) {
		if (s.frameCount != 0) {
			::UnloadSound(s);
		}
	}
	g_sounds.clear();
	for (const Music& m : g_music) {
		if (m.frameCount != 0) {
			::UnloadMusicStream(m);
		}
	}
	g_music.clear();
	g_music_paths.clear();
	StopSynth();
	CloseAudioDevice();
	UnloadRenderTexture(g_canvas);
	g_canvas = {};
	CloseWindow();
}

int RaylibBackend::Width() const { return g_canvas.texture.width; }

int RaylibBackend::Height() const { return g_canvas.texture.height; }

void RaylibBackend::SetFullscreen(const bool fullscreen) {
	if (fullscreen == IsFullscreen()) {
		return;
	}
#if defined(__EMSCRIPTEN__)
	ToggleFullscreen();
#else
	ToggleBorderlessWindowed();
#endif
}

bool RaylibBackend::IsFullscreen() const {
#if defined(__EMSCRIPTEN__)
	return IsWindowFullscreen();
#else
	return IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE);
#endif
}

float RaylibBackend::DeltaTime() const { return GetFrameTime(); }

double RaylibBackend::Time() const { return GetTime(); }

int RaylibBackend::Fps() const { return GetFPS(); }

void RaylibBackend::SetFrameRate(const FrameRate& rate) {
#if !defined(__EMSCRIPTEN__)
	// A browser's animation frame always paces the page, so there is no swap interval to set.
	if (rate.mode == FrameRateMode::VSync) {
		SetWindowState(FLAG_VSYNC_HINT);
	}
	else {
		ClearWindowState(FLAG_VSYNC_HINT);
	}
#endif
	// A target of 0 leaves the Frame unthrottled: vsync paces it, or nothing does.
	SetTargetFPS(rate.mode == FrameRateMode::Capped ? rate.cap : 0);
}

std::string RaylibBackend::AssetDirectory() const {
#if defined(__EMSCRIPTEN__)
	return "/assets";
#else
	return std::string(GetApplicationDirectory()) + "assets";
#endif
}

input::InputSample RaylibBackend::BeginFrame(const input::CursorLock& cursor_lock) {
	profiling::Zone _zone{"Platform::BeginFrame"};
	ApplyCursorLock(cursor_lock.wanted, GetDebugUi().CapturesMouse());

	// Map the mouse from window pixels to canvas pixels, for the game and the debug UI alike. raylib computes
	// (raw + offset) * scale, so the web correction folds into both terms.
	const Rectangle dest = CanvasDest();
	const float to_canvas = CanvasPerWindowPixel();
	const Vector2 raw = RawMousePerWindowPixel();
	SetMouseOffset(static_cast<int>(-dest.x / raw.x), static_cast<int>(-dest.y / raw.y));
	SetMouseScale(to_canvas * raw.x, to_canvas * raw.y);

	BeginDrawing(); // starts raylib's frame timing; the Renderer draws into the Canvas before EndFrame

	// Drained once, so the debug UI and the game both see them.
	std::vector<int> chars;
	for (int ch = GetCharPressed(); ch != 0; ch = GetCharPressed()) {
		chars.push_back(ch);
	}

#ifdef ENGINE_DEBUG_UI
	// Open the debug UI frame before the world progresses, so panel systems can run in any phase
	// and InputModule can withhold captured input. The toggle key is reserved (see SampleInput); it is
	// ignored while typing into an ImGui field, and the toggle frame's typed characters are dropped
	// so it never lands in a text field.
	if (!g_debug_ui->CapturesKeyboard() && ::IsKeyPressed(KeyCodeToRay(input::kDebugUiToggleKey))) {
		g_debug_ui->SetVisible(!g_debug_ui->IsVisible());
		chars.clear();
	}
	if (g_debug_ui->IsVisible()) {
		rlimgui::QueueInput(chars);
	}
	g_debug_ui->BeginFrame(
		{static_cast<float>(g_canvas.texture.width), static_cast<float>(g_canvas.texture.height)},
		GetFrameTime()
	);
#endif
	return SampleInput(chars);
}

void RaylibBackend::EndFrame() {
	profiling::Zone _zone{"Platform::EndFrame"}; // includes GPU present/vsync wait
#ifdef ENGINE_DEBUG_UI
	// Close a frame the OnDebugUI phase never finished (it didn't run) so ImGui's NewFrame/Render pairing holds;
	// nothing is drawn.
	g_debug_ui->EndFrame();
#endif
	ClearBackground(BLACK);
	// Render textures are stored bottom-up, so the negative source height flips the canvas upright. Blending is off
	// for the copy: translucent draws leave the canvas alpha below 1, which would otherwise darken it against black.
	const auto canvas_w = static_cast<float>(g_canvas.texture.width);
	const auto canvas_h = static_cast<float>(g_canvas.texture.height);
	rlDrawRenderBatchActive();
	rlDisableColorBlend();
	DrawTexturePro(
		g_canvas.texture,
		{.x = 0.0F, .y = 0.0F, .width = canvas_w, .height = -canvas_h},
		CanvasDest(),
		{},
		0.0F,
		WHITE
	);
	rlDrawRenderBatchActive();
	rlEnableColorBlend();
	EndDrawing();
}

DebugUi& RaylibBackend::GetDebugUi() {
#ifdef ENGINE_DEBUG_UI
	if (g_debug_ui) {
		return *g_debug_ui;
	}
#endif
	return g_null_debug_ui;
}

int RaylibBackend::LoadSound(const std::string_view path) {
	if (!IsAudioDeviceReady()) {
		return -1;
	}
	const std::string key{path};
	if (const auto it = g_sound_paths.find(key); it != g_sound_paths.end()) {
		return it->second;
	}
	const Sound s = ::LoadSound(key.c_str());
	const int handle = static_cast<int>(g_sounds.size());
	g_sounds.push_back(s);
	g_sound_paths[key] = handle;
	return handle;
}

void RaylibBackend::PlaySound(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	::PlaySound(g_sounds[static_cast<std::size_t>(handle)]);
}

void RaylibBackend::UnloadSound(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	Sound& sound = g_sounds[static_cast<std::size_t>(handle)];
	if (sound.frameCount == 0) {
		return; // already unloaded
	}
	::UnloadSound(sound);
	sound.frameCount = 0;
	std::erase_if(g_sound_paths, [handle](const auto& kv) { return kv.second == handle; });
}

void RaylibBackend::SetSoundPitch(const int handle, const float pitch) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	if (const Sound& sound = g_sounds[static_cast<std::size_t>(handle)]; sound.frameCount != 0) {
		::SetSoundPitch(sound, pitch);
	}
}

void RaylibBackend::SetSoundVolume(const int handle, const float volume) {
	if (handle < 0 || handle >= static_cast<int>(g_sounds.size())) {
		return;
	}
	if (const Sound& sound = g_sounds[static_cast<std::size_t>(handle)]; sound.frameCount != 0) {
		::SetSoundVolume(sound, volume);
	}
}

int RaylibBackend::LoadMusic(const std::string_view path) {
	if (!IsAudioDeviceReady()) {
		return -1;
	}
	const std::string key{path};
	if (const auto it = g_music_paths.find(key); it != g_music_paths.end()) {
		return it->second;
	}
	const Music m = ::LoadMusicStream(key.c_str());
	if (m.frameCount == 0) {
		return -1;
	}
	const int handle = static_cast<int>(g_music.size());
	g_music.push_back(m);
	g_music_paths[key] = handle;
	return handle;
}

void RaylibBackend::UnloadMusic(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	Music& music = g_music[static_cast<std::size_t>(handle)];
	if (music.frameCount == 0) {
		return; // already unloaded
	}
	::UnloadMusicStream(music);
	music.frameCount = 0;
	std::erase_if(g_music_paths, [handle](const auto& kv) { return kv.second == handle; });
}

void RaylibBackend::PlayMusic(const int handle, const bool loop) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	Music& music = g_music[static_cast<std::size_t>(handle)];
	if (music.frameCount == 0) {
		return;
	}
	music.looping = loop;
	::PlayMusicStream(music);
}

void RaylibBackend::StopMusic(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	if (const Music& music = g_music[static_cast<std::size_t>(handle)]; music.frameCount != 0) {
		::StopMusicStream(music);
	}
}

void RaylibBackend::UpdateMusic(const int handle) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	if (const Music& music = g_music[static_cast<std::size_t>(handle)]; music.frameCount != 0) {
		::UpdateMusicStream(music);
	}
}

void RaylibBackend::SetMusicVolume(const int handle, const float volume) {
	if (handle < 0 || handle >= static_cast<int>(g_music.size())) {
		return;
	}
	if (const Music& music = g_music[static_cast<std::size_t>(handle)]; music.frameCount != 0) {
		::SetMusicVolume(music, volume);
	}
}

// ── Procedural audio ──

void RaylibBackend::StartSynth(audio::SynthSource* source) {
	StopSynth();
	if (source == nullptr || !IsAudioDeviceReady()) {
		return;
	}
	// Publish the source before the stream can call back into it.
	g_synth_source.store(source, std::memory_order_release);
	g_synth_stream =
		LoadAudioStream(static_cast<unsigned int>(audio::kSynthSampleRate), kSynthSampleBits, kSynthChannels);
	if (!IsAudioStreamValid(g_synth_stream)) {
		g_synth_source.store(nullptr, std::memory_order_release);
		return;
	}
	SetAudioStreamCallback(g_synth_stream, SynthTrampoline);
	PlayAudioStream(g_synth_stream);
}

void RaylibBackend::StopSynth() {
	if (IsAudioStreamValid(g_synth_stream)) {
		StopAudioStream(g_synth_stream);
		// Unloading takes raylib's audio lock, so no callback is mid-flight once it returns.
		UnloadAudioStream(g_synth_stream);
		g_synth_stream = AudioStream{};
	}
	g_synth_source.store(nullptr, std::memory_order_release);
}

} // namespace engine::platform
