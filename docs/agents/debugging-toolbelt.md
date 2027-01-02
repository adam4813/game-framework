# Debugging toolbelt

The tools for inspecting a running or headless game, and when to use each. `AGENTS.md` points here.

## Running game: Flecs Remote API

The desktop build serves the Flecs REST API on `localhost:27750`, to this machine only (not WASM). A Game Target may bake in its own port,
and `FLECS_REST_PORT=<port>` on launch overrides either; give the tools the same `FLECS_REST_PORT`. Use the `flecs_*` MCP tools or
`node tools/flecs-api.js` (run it with no arguments for its verbs). The `flecs-remote-api` skill covers scene
switching, UI clicks and input overrides.

- **Launch the Debug build** (`cmake --build --preset desktop-debug`, then `build/desktop/games/<game>/Debug/<game>.exe`).
  Flecs asserts only fire in Debug; a Release run reports a clean log while a bad Flecs call goes unnoticed.
  Verify runtime behaviour on Debug, and grep its log for `assert` and `fatal`.
- **After launching, run `node tools/flecs-api.js wait <Leaf>`** with a component only your game registers. It polls
  until the server answers and that component exists. The second check matters: the user often has another game
  instance running, and only one process can hold port 27750. If `wait` times out with "another game on the port?",
  the port belongs to someone else's instance. Leave it running and relaunch yours with a free `FLECS_REST_PORT`.
- **`set` can report `applied: false` when the value did land.** Its read-back misses a value that has already
  moved on (a draining timer) or an entity that has already gone (a Ticket set to expire). Confirm with a `query`
  rather than trusting the flag.
- **Stop only the processes you started**, by PID (`Stop-Process -Id $proc.Id`). Killing by image name
  (`taskkill /IM sandbox.exe`) also kills the user's instances.
- **Query by full dot-path.** `find <Leaf>` prints a component's path (`find Transform` gives
  `engine.spatial.SpatialModule.Transform`). An unresolved name in a query crashes the game.

## Screenshots

`tools/screenshot.ps1` saves a PNG you can read back to check what is drawn:

- **Desktop:** `pwsh tools/screenshot.ps1 -Id $proc.Id -Out shot.png` captures the client area of the process you
  started, at full resolution, even when other windows cover it. `-Process sandbox` picks by name, which can catch
  another instance.
- **Browser (WASM):** `pwsh tools/screenshot.ps1 -Wasm build/wasm/Release -Page sandbox.html -Out web.png` serves
  the build, loads it in headless Chrome, and saves the PNG plus a `.console.log` with the page's console. Grep that
  log for the game's `[info]`/`[error]` lines and for `Aborted`.

- **Every scene of every game:** `node tools/shoot-scenes.mjs desktop|chrome [game...]` shoots the current builds into
  `.scratch/scene-shots/<short sha>/`, to compare how two commits draw. The Chrome run clicks through the UI, so it also
  checks scene switching on web. When a title screen's layout changes, `probe <game>` prints the new button centers for
  the script's `GAMES` table.

- **Desktop on macOS** (no `pwsh`): bring the game to the front, then capture the whole screen and read the PNG back:

  ```bash
  osascript -e 'tell application "System Events" to set frontmost of (first process whose name is "<game>") to true'
  screencapture -x <scratchpad>/shot.png
  ```

  The terminal app needs the Screen Recording permission (System Settings → Privacy & Security). Without it, the
  capture shows only the desktop wallpaper. Prefer the full screen over a `-R x,y,w,h` crop: the region is in points,
  not the PNG's pixels, so a crop guessed from a screenshot misses.

Write screenshots to your scratchpad, not the repo.

## Logs

Each executable writes its log to the directory it was launched from: `game.log` for the sandbox; each Game
Target names its own. Flecs asserts and errors go there too, tagged `[Flecs]`.

## Headless tests

- **Signal Room:** `games/signal-room/tests/room_harness.hpp`. `RoomHarness` loads a Shift, holds or taps keys, steps
  frames at a fixed delta and exposes the world. Its log is `signal_room.log`.
- **Shared fixture:** `tests/support/engine_world.hpp`. `test_support::EngineWorld` is a headless
  `EngineContext` with a `setup` callback (import the Game module there), plus `Step`/`StepSeconds`, `RunUntil`
  (fails at its frame limit), `IsActive<SceneTag>()`, `Lookup`, `Click` (deferred, like the UI system) and
  `Hold`/`Release`/`Tap` (through `KeyOverride`). Any target linking `engine_test_main` can include it. A Game's own
  helpers wrap it. `tests/scene_equivalence` and `tests/unit/engine_world_test.cpp` use it.
- `window::IWindow` (`engine/window/window_backend.hpp`) is the null window and takes an asset directory, so headless
  loads resolve real asset files. An `EngineContext` created with no Window gets one with asset directory `.`.

## Crash tripwire

A headless test or game that dies with no log line (Windows status `-1073740791`, or exit 127 for a missing exe) gets
one round of bisecting: print or log before and after the suspect calls, then rebuild and run once. If the second
round doesn't narrow it, **ask the user for a stack trace**: they run the Debug exe under Visual Studio or WinDbg and
paste the call stack. No debugger is installed for the agent (`lldb` lacks `python311.dll`).

- **Check the fixture first.** A duplicate sibling name in a level aborts Flecs silently; the loader now logs
  `Duplicate entity name` and skips the second.
- **Tests print their own crash reason.** `add_engine_test` executables and `scene_equivalence_test` call
  `InstallCrashVisibility` (`tests/support/crash_visibility.hpp`): warnings flush immediately, uncaught exceptions
  print, and the Windows crash and CRT assert dialogs are off, so a Debug run exits instead of waiting on the user.
  A new test `main` calls it too.
- **Don't relaunch a crashing exe unattended.** A game's Debug build still opens the crash dialog for the user.

## In-game overlays

- **Backtick** toggles the ImGui debug UI: the Engine panel (FPS, entity count), the System Stats panel (world
  totals, per-system timing, telemetry recording) and any game panels.
- **F3** toggles debug render overlays (the `debug_draw` Action, so a game can rebind it).

## Profiling

The `desktop-profile` preset builds with Tracy and JSONL system-stats telemetry (`stats-telemetry.jsonl`). Open the
JSONL in `tools/stats-viewer.html`.
