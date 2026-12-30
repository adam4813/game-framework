# Debug UI Module

An in-game Dear ImGui overlay for tuning panels, debug buttons and (later) editors. Game code draws
through `debug::GetDebugUi(world)`, the backend-agnostic `IDebugUiBackend`, and never includes ImGui.

Press **`** (backtick, `input::kDebugUiToggleKey`) to show/hide it. The key is reserved while the
debug UI is compiled in: the game never sees it, and nothing typed on the toggle frame reaches a text
field. The engine's own panels (Engine, System Stats, GPU Timings) are in the
[dev_panels](../dev_panels/README.md) module.

## Structure

| File | Purpose |
|---|---|
| `debug_ui_backend.hpp/.cpp` | `IDebugUiBackend` (itself the null adapter), `DebugUiSingleton`, `SetBackend`, `GetDebugUi`. |
| `imgui/imgui_debug_ui.hpp/.cpp` | `ImGuiDebugUi`, the ImGui adapter: context, frame, widgets, input-capture flags. |
| `debug_ui_module.hpp/.cpp` | `OnDebugUI` phase, `DebugUiReportCapture` system. |

ImGui's other two parts live with the module that has the library they need: the window feeds it input
(`window/sdl/sdl_window.cpp` through `imgui_impl_sdl3`), and the Renderer draws it and uploads its textures
(`render/webgpu/webgpu_imgui.hpp/.cpp` through `imgui_impl_wgpu`), reading only the draw data.

An imgui binding (`imgui_impl_*`) attaches to ImGui's context, which the world owns and closes before the window and
the Renderer. A window or Renderer that starts one registers its shutdown with `debug::OnImGuiShutdown`, which
`ImGuiDebugUi` runs, newest first, just before it closes the context. The debug UI lays out over
`Window::DebugUiSize()`, the SDL3 window's own size.

## Backends

`DebugUiSingleton` owns the world's `IDebugUiBackend`. The base class is the null adapter, which the module installs when
nothing was set, so a headless world needs no setup. `RunApp` replaces it with `ImGuiDebugUi`
(`debug::SetBackend(world, ...)`) unless the debug UI is compiled out. A test that needs a panel open or input captured
sets its own subclass (`tests/unit/debug_ui_test.cpp`).

## Frame

1. `App::Tick` — the window's poll handles the toggle key and queues input on ImGui, then `BeginFrame` calls
   `ImGui::NewFrame` (only while visible).
2. `DebugUiReportCapture` (PreFrame) — writes `input::DebugUiCapture`, and `InputPoll` (OnLoad) withholds that input
   (see below).
3. Panel systems (any phase up to `OnUpdate`) — call widgets. Use `OnUpdate` for panels whose buttons
   change game state so the change lands this frame.
4. `DebugUiFinish` (`OnDebugUI`, after `OnUIFlush`; in `dev_panels`) — `FinishFrame` ends the ImGui frame and the system sets
   its draw data as `RenderFrame::debug_ui`, which the Renderer draws on top of everything.

## Writing a panel

```cpp
world.system("FaultDebugPanel").kind(flecs::OnUpdate).run([](const flecs::iter& it) {
	auto& ui = debug::GetDebugUi(it.stage());
	if (ui.BeginPanel("Faults")) {
		if (ui.Button("Force jam")) { /* ... */ }
	}
	ui.EndPanel(); // always, even when BeginPanel returned false
}).add<ecs::GameScene>(); // optional: gameplay scenes only (or create it under a scene root in Load())
```

Besides text, buttons, checkboxes, sliders and input fields, it has tree nodes (`TreeNode` / `TreePop`),
tables (`BeginTable`, `TableSetupColumn`, `TableHeadersRow`, `TableNextRow`, `TableNextColumn`, `TableSorting`,
`EndTable`), a line graph over a float array (`PlotLines`) and a stacked area graph of several (`PlotStacked`). `SetNextPanelRect`, called just before `BeginPanel`,
places a panel the first time it opens; afterwards the user's move or resize wins. Unlike `EndPanel`, `TreePop` and `EndTable` are called
only when their opener returned true.

While hidden or compiled out, `BeginPanel` returns false and every widget is a no-op, so panels need
no `#ifdef`s and cost almost nothing.

Panel systems must stay on the main thread (never `.multi_threaded()`): ImGui's context is global and
not thread-safe.

## Input capture

While the pointer is over (or dragging from) a panel, `InputPoll` reports mouse buttons up and zero
delta/scroll. While an ImGui text field is active (`io.WantTextInput`), it reports all keys up and no
typed text. Mouse *position* always flows. While the cursor is locked (`InputSample::cursor_locked`) the mouse gate is
skipped, so a hidden cursor over a panel doesn't zero the look delta; the keyboard gate is unchanged. Focusing a panel, holding a button or dragging a slider does
not take the keyboard from the game (keyboard navigation is off).

## Build

`ENABLE_DEBUG_UI` (CMake option, default ON) compiles it out when OFF: no ImGui link, and
`debug::GetDebugUi(world)` is the null adapter. Verified running on desktop (`sandbox`) and in the
browser (`wasm-release`, `sandbox.html`).
