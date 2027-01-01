# App

The two program entry points (`RunApp` for a game, `RunHeadless` for a Server or tool), the per-frame driver both run,
and the queue for work that has to wait until a frame is over. Not a Flecs module: it registers no components or
systems.

## Structure

- **app.hpp / app.cpp** — `App`, built from an `EngineContext*`. `Tick()` runs one frame; `PostTick()` runs the deferred
  tasks.
- **flecs_remote.hpp / flecs_remote.cpp** — `InitializeRemoteAPI`, which starts the REST server the Flecs Explorer,
  `tools/flecs-api.js` and the `flecs_*` MCP tools talk to. `RunApp` calls it, and `RunHeadless` when asked. Desktop only: the REST server needs TCP
  sockets, so it is compiled out under `__EMSCRIPTEN__`.
- **run_app.hpp / run_app.cpp** — `RunApp(AppConfig, setup)`, the whole Game Target entry point. It is in
  `engine_presentation`; the rest of this folder is in the headless `engine_lib`.
- **run_headless.hpp / run_headless.cpp** — `RunHeadless(HeadlessConfig, setup)`, the entry point with no window, GPU or
  sound device.
- **stop.hpp / stop.cpp** — what both entry points do to stop: `StopSignals` (Ctrl+C and SIGTERM) and `StopProgram`.
- **logging.hpp / logging.cpp** — `InstallLogging`, the log setup both entry points start with.

## A game: `RunApp`

Every Game Target's `main()` is one call. `RunApp` installs the spdlog console and file sinks, routes the Flecs log
to spdlog (`[Flecs]` prefix), installs the Flecs system zones, opens the SDL3 window, the GPU and the
WebGPU Renderer (exiting with 1 when there is no usable GPU), creates the `EngineContext`,
sets the ImGui debug UI (unless it is compiled out; `src/engine/debug/README.md`) and the save backend (`FileSaveStore`
in `saves/` beside the executable on desktop, `LocalStorageSaveStore` on the web; `src/engine/save/README.md`), starts
the Remote API and worker threads (desktop only), runs `setup`, then drives the frame loop (the browser main loop on
WASM) and shuts down ("Stopping", below).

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
`FLECS_REST_PORT` overrides either), `worker_threads` (default 4, 0 for single-threaded) and `save` ("Stopping",
below). `setup` runs after the context exists and threads are set: import the game module there and do any
start-of-game work.

## A headless program: `RunHeadless`

```cpp
#include "engine/app/run_headless.hpp"

int main() {
    return engine::RunHeadless(
        {.log_file = "crabnado-server.log", .frame_rate = 60.0,
         .save = [](flecs::world& world) { crabnado::SaveProgress(world); }},
        [](flecs::world& world) { world.import<crabnado::CrabnadoModule>(); }
    );
}
```

It is in `engine_lib`, so a program using it links no window, GPU or sound device and starts on a machine with no
display. It installs the same logging as `RunApp` (flushing from info up), makes a world on the null backends, keeps
saves in `saves/` and loads assets from `assets/` beside the executable, runs `setup`, then runs Frames until it is
stopped. Presentation systems run too, on the null backends. Desktop only (Linux and Windows).

| `HeadlessConfig` | Default | |
| --- | --- | --- |
| `log_file` | `server.log` | truncated at startup |
| `frame_rate` | 60 | Frames a second; the loop sleeps between them. A late Frame moves the schedule, so no run of short Frames follows; its long `dt` is bounded by the fixed step's catch-up cap |
| `rest_port` | empty | the Flecs API is **off** unless set, whatever `FLECS_REST_PORT` says; when set, the variable overrides the number |
| `worker_threads` | 4 | 0 for single-threaded |
| `save` | none | "Stopping", below |

Build the program with `setup_server_target` (`cmake/GameTarget.cmake`), which names it `<game>_server`, links
`engine_lib` alone, copies the game's assets beside it and leaves it out of web builds:

```cmake
add_executable(crabnado_server src/server_main.cpp ${CRABNADO_SOURCES})
setup_server_target(crabnado_server)
```

`tests/sample_server/` is the smallest one.

## Stopping

Both loops stop between Frames, and only between Frames, when:

- the game sets `window::QuitRequest` (or, in `RunApp`, the player closes the window);
- on desktop, the process gets Ctrl+C or SIGTERM (on Windows: Ctrl+C, Ctrl+Break or closing the console). These don't
  raise `window::CloseRequested`, so a game can't refuse them.

Then each module's `core::StopStep::beforeSave` runs, the config's `save` function runs once, on the real world with
nothing torn down yet, the steps get up to 2 seconds to finish, the world is destroyed and the process exits with 0.
Networking uses these to say goodbye to the other side of a Session (`src/engine/networking/README.md`). A second Ctrl+C or SIGTERM ends the process at once with a non-zero code, for a save that hangs.
Windows gives a program whose console is closed about 5 s to finish.

`save` does not run when the program can't go on (`RunApp` losing its graphics for good, a crash, a forced kill) or on
the web, where closing the tab ends the program without warning.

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

## Remote API

```cpp
#include "engine/app/flecs_remote.hpp"

// Serve on 27750, or on FLECS_REST_PORT when it is set, so several game instances can run side by side.
engine::InitializeRemoteAPI(world);

// A game's own port, still overridable by FLECS_REST_PORT.
engine::InitializeRemoteAPI(world, 27751);

// Two worlds in one process (say a client and an integrated server): FLECS_REST_PORT can name only one port, so let it
// override one world and serve the other on its given port whatever the variable says.
engine::InitializeRemoteAPI(client_world, 27750);
engine::InitializeRemoteAPI(server_world, 27760, engine::RestPortEnv::Ignore);
```

The server listens on 127.0.0.1 only, so nothing on another machine reaches it and Windows Firewall doesn't ask.

A `FLECS_REST_PORT` that isn't a port number (1–65535) is ignored with a warning, and the given port is used.

Configure with `-DENABLE_REST_API=OFF` to compile the server out: CMake defines `ENGINE_NO_REST_API`, and
`InitializeRemoteAPI` then only logs that the API is off, so games call it unconditionally. `kRestApiEnabled` says which
build this is. CI's game artifacts (`build-games.yml`) build this way, so a shipped game opens no debug port.

`InitializeRemoteAPI` also imports `flecs::stats` for the Explorer, but disables the stats addon's pipeline monitors:
they assert when a scene switch leaves a scene's custom pipeline inactive, and nothing here reads pipeline stats.
