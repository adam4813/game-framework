# App

The per-frame driver a game's `main` runs, and the queue for work that has to wait until a frame is over. Not a Flecs
module: it registers no components or systems.

## Structure

- **app.hpp / app.cpp** — `App`, built from an `EngineContext*`. `Tick()` runs one frame; `PostTick()` runs the deferred
  tasks.
- **deferred_task_queue.hpp** — `DeferredTaskQueue`, a FIFO of `std::function<void()>`. `EngineContext` owns one.

- **run_app.hpp / run_app.cpp** — `RunApp(AppConfig, setup)`, the whole Game Target entry point.

## Entry point

Every Game Target's `main()` is one call. `RunApp` installs the spdlog console and file sinks, routes the Flecs log
to spdlog (`[Flecs]` prefix), installs the Flecs system zones, opens the window and the Renderer (raylib's, or with
`ENGINE_RENDERER=webgpu` the SDL3 window, the GPU and the WebGPU Renderer, exiting with 1 when there is no GPU), creates
the `EngineContext`,
sets the ImGui debug UI (unless it is compiled out; `src/engine/debug/README.md`) and the save backend (`FileSaveStore`
in `saves/` beside the executable on desktop, `LocalStorageSaveStore` on the web; `src/engine/save/README.md`), starts
the Remote API and worker threads (desktop only), runs `setup`, then drives the frame loop (the browser main loop on
WASM) and shuts down.

```cpp
int main() {
    return engine::RunApp(
        {.window_title = "Crabnado", .window_width = 1280, .window_height = 720,
         .log_file = "crabnado.log", .rest_port = 27751},
        [](flecs::world& world) { world.import<crabnado::CrabnadoModule>(); }
    );
}
```

`AppConfig` holds the per-game inputs: title, size, log file name, an optional REST port (empty means 27750;
`FLECS_REST_PORT` overrides either) and `worker_threads` (default 4, 0 for single-threaded). `setup` runs after the
context exists and threads are set: import the game module there and do any start-of-game work.

## Usage

The loop `RunApp` runs, for reference:

```cpp
engine::App app(context.get());

while (!app.QuitRequested()) { // window::QuitRequest
    app.Tick();      // PollWindow (fills the InputSample) -> fixed_step::RunFrame(world, dt) -> Render -> Present
    app.PostTick();  // runs the queued deferred tasks
}
```

The WASM build calls the same two methods from the `emscripten_set_main_loop` callback.

`Tick()` takes `dt` from `window::FrameClock` and hands the frame to `fixed_step::RunFrame`
(see `engine/fixed_step/README.md`); it does no simulation of its own.

### Stepping something of your own before the Frame

`Tick()` is `PollFrame()` then `RunFrame()`. Use `Tick()` unless the Game must know this Frame's `dt` before the
world runs, such as stepping a second, headless world beside the Client's:

```cpp
app.PollFrame();                                          // fills window::FrameClock and the InputSample
const float dt = world.get<window::FrameClock>().dt;      // this Frame's dt
server_world.progress(dt);                                // the Game's own work
app.RunFrame();                                           // debug UI begin -> RunFrame -> Render -> Present
```

Call `RunFrame()` once after each `PollFrame()`. Without a poll in between it runs again on the last Frame's input
and `dt`. Both calls are main-thread only, like `Tick()`.

### Deferring work past the frame

Queue a task from a system, an observer or a UI callback when it must not run inside the frame, such as work that
changes the active scene or destroys the entity running the callback:

```cpp
world.get<EngineContextRef>().ptr->GetDeferredTaskQueue().Enqueue([this]() { SetupPathfindingAgent(); });
```

- Tasks run in enqueue order during the next `PostTick()`, after the Frame is presented.
- `ProcessTasks()` drains until the queue is empty, so a task that enqueues another runs it in the same `PostTick()`.
- The queue is not thread-safe. Enqueue from the main thread, not from a multithreaded system.

## Systems registered

None.
