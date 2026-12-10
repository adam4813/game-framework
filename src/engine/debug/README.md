# Debug UI Module

An in-game Dear ImGui overlay for tuning panels, debug buttons and (later) editors. Game code draws
through the backend-agnostic `platform::DebugUi` interface and never includes ImGui or Raylib.

Press **`** (backtick, `input::kDebugUiToggleKey`) to show/hide it. The key is reserved while the
debug UI is compiled in: the game never sees it, and nothing typed on the toggle frame reaches a text
field. Two panels are built in:

- **Engine**: FPS, frame time and the live entity count.
- **System Stats**: the world's per-frame totals (frame, system, merge, emit ms and observer runs) with a graph of
  each over the last samples; the render stats; and a sortable table of systems (ms, matched entities, a sparkline)
  under collapsible module rollups, colored by severity. The **Record telemetry** checkbox writes
  `stats-telemetry.jsonl` for `tools/stats-viewer.html`. It only draws: `profiling::SystemStats` holds the data,
  sampled by the profiling module while the panel is open or telemetry records (`src/engine/profiling/README.md`).

## Structure

| File                                    | Purpose                                                                   |
|-----------------------------------------|---------------------------------------------------------------------------|
| `platform/debug_ui.hpp`                 | `DebugUi` interface. The base class is the no-op (compiled-out) version.  |
| `platform/imgui/imgui_debug_ui.hpp/.cpp`| ImGui implementation: context, frame, widgets, input-capture flags.       |
| `platform/raylib/rl_imgui.hpp/.cpp`     | Raylib bridge (vendored from rlImGui): font upload, input feed, rendering.|
| `debug/debug_ui_module.hpp/.cpp`        | `OnDebugUI` phase, `DebugUiFinish` system, built-in `EngineDebugPanel`.   |
| `debug/system_stats_panel.hpp/.cpp`     | Built-in `SystemStatsPanel`, drawn from `profiling::SystemStats`.         |

## Frame

1. `App::Tick` — the window's poll handles the toggle key and queues input on ImGui, then `DebugUi::BeginFrame` calls
   `ImGui::NewFrame` (only while visible).
2. `InputPoll` (OnLoad) — withholds input the UI captured (see below).
3. Panel systems (any phase up to `OnUpdate`) — call widgets. Use `OnUpdate` for panels whose buttons
   change game state so the change lands this frame.
4. `DebugUiFinish` (`OnDebugUI`, after `OnUIFlush`) — `DebugUi::FinishFrame` ends the ImGui frame and the system sets
   its draw data as `RenderFrame::debug_ui`, which the Renderer draws on top of everything.

## Writing a panel

```cpp
world.system("FaultDebugPanel").kind(flecs::OnUpdate).run([](const flecs::iter& it) {
	auto& ui = it.world().get<platform::PlatformRef>().ptr->GetDebugUi();
	if (ui.BeginPanel("Faults")) {
		if (ui.Button("Force jam")) { /* ... */ }
	}
	ui.EndPanel(); // always, even when BeginPanel returned false
}).add<scene::GameScene>(); // optional: gameplay scenes only (or create it under a scene root in Load())
```

Besides text, buttons, checkboxes, sliders and input fields, `DebugUi` has tree nodes (`TreeNode` / `TreePop`),
tables (`BeginTable`, `TableSetupColumn`, `TableHeadersRow`, `TableNextRow`, `TableNextColumn`, `TableSorting`,
`EndTable`) and a line graph over a float array (`PlotLines`). `SetNextPanelRect`, called just before `BeginPanel`,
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
`Platform::GetDebugUi()` returns the no-op `DebugUi`. Verified running on desktop (`sandbox`) and in the
browser (`wasm-release`, `sandbox.html`); rendering goes through rlgl, so WebGL needs nothing extra.
